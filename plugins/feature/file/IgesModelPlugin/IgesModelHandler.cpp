/**
 * @file IgesModelHandler.cpp
 * @brief IGES 模型文件处理器实现
 * @author 范成通
 */
#include "IgesModelHandler.h"
#include "Core.h"
#include "ComponentData.h"
#include "GeometryData.h"
#include "IgesXdeComponentBuilder.h"
#include "ModelData.h"
#include "ModelLayer.h"

#include <BRepBuilderAPI_Copy.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <IGESControl_Writer.hxx>
#include <TDocStd_Document.hxx>
#include <TopoDS_Shape.hxx>
#include <XCAFApp_Application.hxx>
#include <spdlog/spdlog.h>

namespace systems::io {

/**
 * @brief 读取 IGES 文件
 */
std::optional<ComponentDatas> IgesModelHandler::readComponents(const fs::path& path)
{
    Handle(TDocStd_Document) doc;
    Handle(XCAFApp_Application)::DownCast(XCAFApp_Application::GetApplication())
        ->NewDocument("MDTV-XCAF", doc);

    IGESCAFControl_Reader reader;
    // 使用UTF-8编码字符串路径，配合C++17 std::filesystem处理中文路径
    IFSelect_ReturnStatus stat = reader.ReadFile(core::pathUtf8(path).c_str());
    if (stat != IFSelect_RetDone) {
        spdlog::error("Failed to read IGES file: {}", core::pathUtf8(path));
        return std::nullopt;
    }

    if (!reader.Transfer(doc)) {
        spdlog::error("Failed to transfer IGES file: {}", core::pathUtf8(path));
        return std::nullopt;
    }

    return IgesXdeComponentBuilder::buildComponents(*doc);
}

/**
 * @brief 写入 IGES 文件
 */
void IgesModelHandler::writeComponents(const ModelLayer& mgr,
    const std::vector<Index>& component_ids,
    const fs::path& path)
{
    if (component_ids.empty()) {
        spdlog::error("IgesModelHandler: writeComponents called with empty component_ids");
        return;
    }

    // 默认 Faces 模式会把实体拆成独立曲面，BRep 模式保留共享边、壳和实体。
    IGESControl_Writer writer("MM", 1);
    bool has_shape = false;
    for (Index cid : component_ids) {
        const ComponentData* comp = mgr.findComponent(cid);
        if (!comp) {
            spdlog::warn("IgesModelHandler: component {} not found, skip", cid);
            continue;
        }
        if (!comp->geometry || !comp->geometry->rootShape) {
            spdlog::warn("IgesModelHandler: component {} has no geometry(rootShape), skip", cid);
            continue;
        }
        // 每个组件独立写成一个 IGES 根，组件内的多个形状仍属于同一组。
        // 只复制拓扑，复用只读曲线曲面，不携带原离散缓存。
        const TopoDS_Shape shape = BRepBuilderAPI_Copy(*comp->geometry->rootShape, false, false).Shape();
        if (!writer.AddShape(shape)) {
            spdlog::error("IgesModelHandler: failed to transfer component {} to IGES writer", cid);
            return;
        }
        has_shape = true;
    }

    if (!has_shape) {
        spdlog::error("IgesModelHandler: no geometry shapes to export for given components");
        return;
    }

    writer.ComputeModel();

    // 写入文件，使用UTF-8编码字符串路径
    Standard_Boolean writeStatus = writer.Write(core::pathUtf8(path).c_str());
    if (!writeStatus) {
        spdlog::error("IgesModelHandler: Failed to write IGES file: {}", core::pathUtf8(path));
        return;
    }

    spdlog::info("IgesModelHandler: Successfully wrote IGES file: {}", core::pathUtf8(path));
}

} // namespace systems::io
