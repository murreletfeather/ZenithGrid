#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// 只用保留前缀识别本插件生成的互斥分组，普通载荷和材料集合允许重叠。
inline constexpr std::string_view componentSetPrefix = "ZG_COMPONENT_";

struct CellBlock {
    std::string type;
    std::vector<std::vector<int>> data; // zero-based node indices
    // original Abaqus TYPE (if present) to allow round-trip writing
    std::string abaqus_type;
    std::string component_set; // 同一组件的面、体、边块共用一个 ELSET
};

struct Mesh_meshIO {
    std::vector<std::vector<double>> points; // [npoints][dim]
    std::vector<CellBlock> cells;

    std::unordered_map<std::string, std::vector<int>> point_sets;
    // cell_sets maps name -> list of arrays, one per cell block
    std::unordered_map<std::string, std::vector<std::vector<int>>> cell_sets;
    // 集合标签使用 ASCII 编号，原始名称单独保存在注释中，以支持重名和中文。
    std::unordered_map<std::string, std::string> component_names;
};

// Read Abaqus .inp file and return Mesh
Mesh_meshIO read_abaqus(const std::filesystem::path& filename);

// Write Mesh to Abaqus .inp
void write_abaqus(const std::filesystem::path& filename, const Mesh_meshIO& mesh, const std::string& float_fmt = "%.16e", bool translate_cell_names = true);
