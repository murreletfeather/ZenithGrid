/**
 * @file InpModelHandler.cpp
 * @brief Abaqus INP 网格与模型组件之间的转换。
 */
#include "InpModelHandler.h"
#include "ComponentData.h"
#include "Core.h"
#include "MeshData.h"
#include "ModelLayer.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <numeric>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include "AbaqusPrecessConverter.h"
#include "abaqus_io.h"

namespace systems::io {
namespace {
    std::string componentSetName(size_t index)
    {
        return std::string(componentSetPrefix) + std::to_string(index + 1);
    }

    std::unique_ptr<ComponentData> makeComponent(const Mesh_meshIO& source, const std::string& name)
    {
        auto component = std::make_unique<ComponentData>();
        component->id = -1;
        component->name = name;
        component->mesh = std::make_unique<MeshData>();
        convert_abaqus_to_meshdata(source, *component->mesh);
        return component;
    }

    // 只恢复本插件写出的完整分区。第三方材料集、约束集可以重叠，不能用来推断组件。
    ComponentDatas readComponentsBySet(Mesh_meshIO& source)
    {
        ComponentDatas components;
        if (!source.point_sets.contains(componentSetName(0)) || !source.point_sets.contains(componentSetName(1))
            || std::any_of(source.cells.begin(), source.cells.end(), [](const auto& block) { return block.component_set.empty(); })) {
            components.push_back(makeComponent(source, "Comp_0"));
            return components;
        }

        // 同一组件可以有多个单元类型，甚至只有节点；按节点集的顺序恢复原局部编号。
        std::unordered_map<std::string, std::vector<CellBlock>> blocks;
        for (auto& block : source.cells)
            blocks[block.component_set].push_back(std::move(block));

        std::vector<int> local_ids(source.points.size(), -1);
        size_t point_count = 0;
        for (size_t i = 0; i < source.point_sets.size(); ++i) {
            const auto key = componentSetName(i);
            const auto set = source.point_sets.find(key);
            if (set == source.point_sets.end())
                break;

            Mesh_meshIO part;
            const auto& ids = set->second;
            part.points.reserve(ids.size());
            for (const int id : ids) {
                if (id < 0 || static_cast<size_t>(id) >= source.points.size() || local_ids[id] != -1)
                    throw std::runtime_error("INP 组件节点集包含重复或越界的节点。");
                local_ids[id] = static_cast<int>(part.points.size());
                part.points.push_back(std::move(source.points[id]));
            }
            point_count += ids.size();

            // 仅允许本组的局部点号，避免把相邻组件的点错误地接入当前单元。
            if (auto it = blocks.find(key); it != blocks.end()) {
                part.cells = std::move(it->second);
                blocks.erase(it);
                for (auto& block : part.cells) {
                    for (auto& row : block.data) {
                        for (int& id : row) {
                            if (id < 0 || static_cast<size_t>(id) >= local_ids.size() || local_ids[id] < 0)
                                throw std::runtime_error("INP 单元引用了其他组件的节点。");
                            id = local_ids[id];
                        }
                    }
                }
            }
            for (const int id : ids)
                local_ids[id] = -2; // 已分配给先前组件，后续组件不可再使用。
            const auto name = source.component_names.find(key);
            components.push_back(makeComponent(part, name == source.component_names.end() ? key : name->second));
        }
        if (point_count != source.points.size() || !blocks.empty())
            throw std::runtime_error("INP 组件分组未覆盖全部节点或单元。");
        return components;
    }

    void appendComponent(Mesh_meshIO& output, const ComponentData& component, const std::string& key)
    {
        const auto& mesh = *component.mesh;
        if (mesh.vertex_positions_.size() != static_cast<size_t>(mesh.vertex_count_)
            || output.points.size() > static_cast<size_t>(std::numeric_limits<int>::max() - mesh.vertex_count_))
            throw std::runtime_error("INP 组件的节点数量无效或超出编号范围。");

        // 每个组件独立转换，避免相同类型（尤其是显式边）跨组件复用单元块。
        Mesh_meshIO part;
        convert_meshdata_to_abaqus(mesh, part);
        const auto base = static_cast<int>(output.points.size());
        if (!key.empty()) {
            auto& nodes = output.point_sets[key];
            nodes.resize(part.points.size());
            std::iota(nodes.begin(), nodes.end(), base);
            output.component_names.emplace(key, component.name);
        }
        for (auto& point : part.points)
            output.points.push_back(std::move(point));
        for (auto& block : part.cells) {
            block.component_set = key;
            for (auto& row : block.data) {
                for (int& id : row) {
                    if (id < 0 || id >= mesh.vertex_count_)
                        throw std::runtime_error("INP 单元引用了无效的组件局部节点。");
                    id += base;
                }
            }
            output.cells.push_back(std::move(block));
        }
    }
}

std::optional<ComponentDatas> InpModelHandler::readComponents(const fs::path& path)
{
    try {
        if (path.u8string().find(u8"..") != std::u8string::npos) {
            spdlog::error("InpModelHandler::readComponents: relative paths with .. are not allowed");
            return std::nullopt;
        }
        auto mesh = read_abaqus(path);
        return readComponentsBySet(mesh);
    } catch (const std::exception& e) {
        spdlog::error("InpModelHandler::readComponents: exception reading {}: {}", core::pathUtf8(path), e.what());
        return std::nullopt;
    }
}

void InpModelHandler::writeComponents(const ModelLayer& mgr,
    const std::vector<Index>& component_ids,
    const fs::path& path)
{
    if (path.u8string().find(u8"..") != std::u8string::npos)
        throw std::runtime_error("INP 输出路径不能包含 ..。");

    std::vector<const ComponentData*> parts;
    for (Index id : component_ids) {
        const auto* component = mgr.findComponent(id);
        if (!component || !component->mesh || component->mesh->vertex_count_ <= 0) {
            spdlog::warn("InpModelHandler: component {} has no mesh vertices, skip", id);
            continue;
        }
        parts.push_back(component);
    }
    if (parts.empty())
        throw std::runtime_error("没有可导出的网格节点，请先生成网格再导出 Abaqus INP。");

    // 单组件沿用原有的平铺文件。多组件仍使用全局唯一编号，额外写入对应的节点集与单元集。
    Mesh_meshIO output;
    for (size_t i = 0; i < parts.size(); ++i)
        appendComponent(output, *parts[i], parts.size() == 1 ? std::string() : componentSetName(i));
    write_abaqus(path, output);
    spdlog::info("InpModelHandler::writeComponents: wrote Abaqus .inp to {}", core::pathUtf8(path));
}

} // namespace systems::io
