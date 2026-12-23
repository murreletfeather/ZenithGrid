/**
 * @file TestIgesModelHandler.cpp
 * @brief IGES 模型文件处理器单元测试
 * @author PreCess Team
 */
#include "IgesModelHandler.h"
#include "ComponentData.h"
#include "GeometryData.h"
#include "MeshData.h"
#include "ModelLayer.h"
#include "TempFile.h"

#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shape.hxx>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

static ComponentDatas makeGeometryModel(
    const TopoDS_Shape& shape,
    const std::string& componentName)
{
    ComponentDatas comps;
    auto component = std::make_unique<ComponentData>();
    component->id = -1;
    component->name = componentName;

    auto geometry = std::make_unique<GeometryData>();
    geometry->rootShape = std::make_unique<TopoDS_Shape>(shape);
    component->geometry = std::move(geometry);

    comps.push_back(std::move(component));
    return comps;
}

static std::vector<Index> addModelAndGetComponentIds(
    ModelLayer& layer,
    ComponentDatas comps)
{
    const Index modelId = layer.addModel("model", std::move(comps));
    REQUIRE(modelId >= 0);

    std::vector<Index> componentIds = layer.modelById(modelId)->componentIds();
    REQUIRE(!componentIds.empty());

    return componentIds;
}

static void requireReadableGeometryModel(const ComponentDatas& read_components)
{
    REQUIRE(!read_components.empty());

    bool hasValidGeometry = false;
    for (const auto& component : read_components) {
        if (component
            && component->geometry
            && component->geometry->rootShape
            && !component->geometry->rootShape->IsNull()) {
            REQUIRE(component->geometry->rootShape->ShapeType() == TopAbs_COMPOUND);
            for (TopoDS_Iterator it(*component->geometry->rootShape); it.More(); it.Next())
                REQUIRE(it.Value().ShapeType() != TopAbs_COMPOUND);
            hasValidGeometry = true;
            break;
        }
    }

    REQUIRE(hasValidGeometry);
}

//! @brief 按拓扑身份去重，区分共用边和位置重合的独立边。
static int countSubshapes(const TopoDS_Shape& shape, TopAbs_ShapeEnum type)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> shapes;
    TopExp::MapShapes(shape, type, shapes);
    return shapes.Extent();
}

//! @brief 将选中的全部组件写入同一个 IGES 文件并回读。
static ComponentDatas roundTripComponents(ComponentDatas components)
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;
    const auto expected_count = components.size();
    const auto ids = addModelAndGetComponentIds(layer, std::move(components));
    auto path = core::TempFile::instance().path();
    path.replace_extension(".igs");
    io.writeComponents(layer, ids, path);
    auto result = io.readComponents(path);
    REQUIRE(result);
    REQUIRE(result->size() == expected_count);
    return std::move(*result);
}

/**
 * @brief 创建测试：英文路径下立方体读写回环测试
 */
TEST_CASE("IgesModelHandler::writeComponents()/readComponents() - English path")
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;
    fs::path out = core::TempFile::instance().path().string() + ".igs";

    // 步骤1: 使用 OpenCASCADE 创建立方体
    TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0);
    REQUIRE(!box.IsNull());

    // 步骤2: 包装为组件化 GeometryData
    std::vector<Index> componentIds = addModelAndGetComponentIds(
        layer,
        makeGeometryModel(box, "Box"));

    // 步骤3: 写入 IGES 文件
    REQUIRE_NOTHROW(io.writeComponents(layer, componentIds, out));
    REQUIRE(fs::exists(out));

    // 步骤4: 读取 IGES 文件
    std::optional<ComponentDatas> read_components;
    REQUIRE_NOTHROW(read_components = io.readComponents(out));
    REQUIRE(read_components.has_value());

    // 步骤5: 验证读取到有效的组件化 Geometry 几何
    requireReadableGeometryModel(*read_components);
    REQUIRE(read_components->size() == 1);
    const auto& shape = *read_components->front()->geometry->rootShape;
    CHECK(countSubshapes(shape, TopAbs_VERTEX) == 8);
    CHECK(countSubshapes(shape, TopAbs_EDGE) == 12);
    CHECK(countSubshapes(shape, TopAbs_FACE) == 6);
    CHECK(countSubshapes(shape, TopAbs_SHELL) == 1);
    CHECK(countSubshapes(shape, TopAbs_SOLID) == 1);
    CHECK(BRepCheck_Analyzer(shape).IsValid());
}

TEST_CASE("IgesModelHandler preserves four components with one or more solids each")
{
    const int solids_per_component = GENERATE(1, 2);
    ComponentDatas components;
    for (int i = 0; i < 4; ++i) {
        auto component = std::make_unique<ComponentData>();
        component->geometry = std::make_unique<GeometryData>();
        for (int j = 0; j < solids_per_component; ++j) {
            const gp_Pnt origin(20.0 * i, 10.0 * j, 0.0);
            component->geometry->appendRootShape(BRepPrimAPI_MakeBox(origin, 2.0, 3.0, 4.0).Shape());
        }
        components.push_back(std::move(component));
    }

    // 不依赖回读顺序；各组件质心和体积同时验证位置与组件内的实体归属。
    std::vector<double> centers;
    for (const auto& component : roundTripComponents(std::move(components))) {
        REQUIRE(component);
        REQUIRE(component->geometry);
        REQUIRE(component->geometry->rootShape);
        const auto& shape = *component->geometry->rootShape;
        REQUIRE(countSubshapes(shape, TopAbs_SOLID) == solids_per_component);
        CHECK(BRepCheck_Analyzer(shape).IsValid());
        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        CHECK(props.Mass() == Catch::Approx(24.0 * solids_per_component));
        centers.push_back(props.CentreOfMass().X());
    }
    std::sort(centers.begin(), centers.end());
    for (size_t i = 0; i < centers.size(); ++i)
        CHECK(centers[i] == Catch::Approx(20.0 * i + 1.0));
}

TEST_CASE("IgesModelHandler keeps standalone vertices, edges and faces alongside solids")
{
    // 切换到 BRep 后，独立的低维形状也应各自保留为一个组件。
    ComponentDatas components;
    for (const auto type : { TopAbs_VERTEX, TopAbs_EDGE, TopAbs_FACE, TopAbs_SOLID }) {
        const gp_Pnt origin(10.0 * components.size(), 0.0, 0.0);
        const TopoDS_Shape box = BRepPrimAPI_MakeBox(origin, 2.0, 3.0, 4.0).Shape();
        TopExp_Explorer explorer(box, type);
        REQUIRE(explorer.More());
        auto component = std::make_unique<ComponentData>();
        component->geometry = std::make_unique<GeometryData>();
        component->geometry->setRootShape(explorer.Current());
        components.push_back(std::move(component));
    }

    std::vector<TopAbs_ShapeEnum> types;
    for (const auto& component : roundTripComponents(std::move(components))) {
        REQUIRE(component);
        REQUIRE(component->geometry);
        REQUIRE(component->geometry->rootShape);
        TopoDS_Iterator child(*component->geometry->rootShape);
        REQUIRE(child.More());
        types.push_back(child.Value().ShapeType());
        child.Next();
        CHECK_FALSE(child.More());
    }
    std::sort(types.begin(), types.end());
    CHECK(types == std::vector<TopAbs_ShapeEnum> { TopAbs_SOLID, TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX });
}

/**
 * @brief 创建测试：中文文件名（仅文件名含中文）
 */
TEST_CASE("IgesModelHandler::writeComponents()/readComponents() - Chinese filename")
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;

    // 创建中文文件名
    fs::path out = core::TempFile::instance().path();
    out.replace_filename("测试_立方体_" + out.stem().string() + ".igs");

    // 步骤1: 使用 OpenCASCADE 创建立方体
    TopoDS_Shape box = BRepPrimAPI_MakeBox(15.0, 25.0, 35.0);
    REQUIRE(!box.IsNull());

    // 步骤2: 包装为组件化 GeometryData
    std::vector<Index> componentIds = addModelAndGetComponentIds(
        layer,
        makeGeometryModel(box, "中文立方体"));

    // 步骤3: 写入 IGES 文件
    REQUIRE_NOTHROW(io.writeComponents(layer, componentIds, out));
    REQUIRE(fs::exists(out));

    // 步骤4: 读取 IGES 文件
    std::optional<ComponentDatas> read_components;
    REQUIRE_NOTHROW(read_components = io.readComponents(out));
    REQUIRE(read_components.has_value());

    // 步骤5: 验证读取到有效的组件化 Geometry 几何
    requireReadableGeometryModel(*read_components);
}

/**
 * @brief 创建测试：中文完整路径（目录+文件名均含中文）
 */
TEST_CASE("IgesModelHandler::writeComponents()/readComponents() - Chinese full path")
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;

    // 创建中文目录 + 中文文件名的完整路径
    fs::path out = core::TempFile::instance().path();
    out = out.parent_path() / "测试数据目录" / "子目录_模型" / ("测试_立方体_" + out.stem().string() + ".igs");
    fs::create_directories(out.parent_path());

    // 步骤1: 使用 OpenCASCADE 创建立方体
    TopoDS_Shape box = BRepPrimAPI_MakeBox(12.0, 22.0, 32.0);
    REQUIRE(!box.IsNull());

    // 步骤2: 包装为组件化 GeometryData
    std::vector<Index> componentIds = addModelAndGetComponentIds(
        layer,
        makeGeometryModel(box, "完整路径立方体"));

    // 步骤3: 写入 IGES 文件
    REQUIRE_NOTHROW(io.writeComponents(layer, componentIds, out));
    REQUIRE(fs::exists(out));

    // 步骤4: 读取 IGES 文件
    std::optional<ComponentDatas> read_components;
    REQUIRE_NOTHROW(read_components = io.readComponents(out));
    REQUIRE(read_components.has_value());

    // 步骤5: 验证读取到有效的组件化 Geometry 几何
    requireReadableGeometryModel(*read_components);
}

/**
 * @brief 创建测试：球体读写回环测试
 */
TEST_CASE("IgesModelHandler::writeComponents()/readComponents() - Sphere test")
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;
    fs::path out = core::TempFile::instance().path().string() + "_sphere.igs";

    // 步骤1: 使用 OpenCASCADE 创建球体
    TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(50.0);
    REQUIRE(!sphere.IsNull());
    GProp_GProps expected;
    BRepGProp::VolumeProperties(sphere, expected);
    BRepMesh_IncrementalMesh mesh(sphere, 0.5);
    const auto face = TopoDS::Face(TopExp_Explorer(sphere, TopAbs_FACE).Current());
    TopLoc_Location location;
    const auto triangulation = BRep_Tool::Triangulation(face, location);
    REQUIRE_FALSE(triangulation.IsNull());

    // 步骤2: 包装为组件化 GeometryData
    std::vector<Index> componentIds = addModelAndGetComponentIds(
        layer,
        makeGeometryModel(sphere, "Sphere"));

    // 步骤3: 写入 IGES 文件
    REQUIRE_NOTHROW(io.writeComponents(layer, componentIds, out));
    REQUIRE(fs::exists(out));
    CHECK(BRep_Tool::Triangulation(face, location) == triangulation);
    GProp_GProps source_after;
    BRepGProp::VolumeProperties(sphere, source_after);
    CHECK(source_after.Mass() == Catch::Approx(expected.Mass()).epsilon(1e-12));

    // 步骤4: 读取 IGES 文件
    std::optional<ComponentDatas> read_components;
    REQUIRE_NOTHROW(read_components = io.readComponents(out));
    REQUIRE(read_components.has_value());

    // 步骤5: 验证读取到有效的组件化 Geometry 几何
    requireReadableGeometryModel(*read_components);
    double volume = 0.0;
    for (const auto& component : *read_components) {
        GProp_GProps actual;
        BRepGProp::VolumeProperties(*component->geometry->rootShape, actual);
        volume += actual.Mass();
    }
    CHECK(volume == Catch::Approx(expected.Mass()).epsilon(1e-6));
}

/**
 * @brief 测试：非 Geometry 模型写入（错误处理测试）
 */
TEST_CASE("IgesModelHandler::writeComponents() - Non-Geometry component handling")
{
    systems::io::IgesModelHandler io;
    ModelLayer layer;
    fs::path out = core::TempFile::instance().path().string() + "_non_geometry.igs";

    if (fs::exists(out)) {
        fs::remove(out);
    }

    // 创建一个非 Geometry 组件模型（只有 MeshData，没有 GeometryData）
    auto meshData = std::make_unique<MeshData>();
    ComponentDatas comps;
    auto comp = std::make_unique<ComponentData>();
    comp->id = -1;
    comp->mesh = std::move(meshData);
    comps.push_back(std::move(comp));
    std::vector<Index> componentIds = addModelAndGetComponentIds(layer, std::move(comps));

    // 应该不会抛出异常，但会记录错误日志，不写入文件
    REQUIRE_NOTHROW(io.writeComponents(layer, componentIds, out));
    REQUIRE_FALSE(fs::exists(out));
}
