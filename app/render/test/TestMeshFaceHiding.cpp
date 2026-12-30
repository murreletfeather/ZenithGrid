#include "MakeMeshDataVtk.h"
#include "MakeMeshData.h"

#include "FaceHideFilter.h"
#include "MeshActorManager.h"
#include "MeshActorSelectOp.h"
#include "MeshAreaPick.h"
#include "MeshIdQuery.h"
#include "MeshPipelineData.h"
#include "SelectorHighlight.h"
#include "TestMeshActorWithData.h"
#include "renderStrategy/AttriRenderStrategyScalar.h"
#include "renderStrategy/AttriRenderStrategyVector.h"
#include "renderStrategy/AttributeOperator.h"
#include <catch2/catch_test_macros.hpp>
#include <vtkActor.h>
#include <vtkAlgorithmOutput.h>
#include <vtkCamera.h>
#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDoubleArray.h>
#include <vtkGlyph3D.h>
#include <vtkHardwarePicker.h>
#include <vtkHardwareSelector.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPartitionedDataSet.h>
#include <vtkPlane.h>
#include <vtkPlanes.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkPropCollection.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkScalarBarActor.h>
#include <vtkSelection.h>
#include <vtkSmartPointer.h>
#include <vtkTrivialProducer.h>
#include <vtkUnstructuredGrid.h>
#include <vtkWindowToImageFilter.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

//! @brief 面管线测试环境：加载演示网格，提供经 mapper 出口读取过滤结果的辅助
struct FaceHidingEnv {
    MeshData mesh;
    vtkSmartPointer<vtkRenderer> renderer;
    std::shared_ptr<TestMeshActorWithData> actor;

    //! @brief 加载指定网格，未提供输入时使用既有演示网格。
    explicit FaceHidingEnv(MeshData input_mesh = { })
        : mesh(std::move(input_mesh))
    {
        // MeshDataVtk 持有 mesh 成员的引用，mesh 须随本对象保活
        MeshDataVtk model_data = MakeMeshDataVtk(mesh);
        renderer = vtkSmartPointer<vtkRenderer>::New();
        actor = std::make_shared<TestMeshActorWithData>(renderer);
        actor->loadModelData(model_data);
    }

    //! @brief 更新 mapper 的数据生产者并读取已发布的面过滤结果。
    vtkPolyData* faceOutput()
    {
        MeshActorSelectOp select_op(actor);
        auto* face_actor = vtkActor::SafeDownCast(&select_op.getFaceActor());
        auto* mapper = face_actor ? vtkPolyDataMapper::SafeDownCast(face_actor->GetMapper()) : nullptr;
        if (!mapper)
            return nullptr;

        // 渲染端只能更新轻量数据生产者，不能反向执行测试所属线程的数据过滤器。
        auto* connection = mapper->GetInputConnection(0, 0);
        if (auto* producer = connection ? connection->GetProducer() : nullptr)
            producer->Update();
        return mapper->GetInput();
    }
};

//! @brief 读取面管线上透传的 PrecessFaceIds（原模型面 id），并排序便于比对
//!
//! 关键回归点：过滤器必须把该数组按 vtkIdTypeArray 原类型透传（vtkRemovePolyData
//! 会把整型属性提升为 vtkFloatArray，下游拾取 id 的 SafeDownCast 将失效）。
std::vector<vtkIdType> faceIdValues(vtkPolyData* poly)
{
    auto* face_ids = vtkIdTypeArray::SafeDownCast(poly->GetCellData()->GetArray("PrecessFaceIds"));
    REQUIRE(face_ids != nullptr);
    REQUIRE(std::string(face_ids->GetClassName()) == "vtkIdTypeArray");

    std::vector<vtkIdType> values;
    values.reserve(face_ids->GetNumberOfTuples());
    for (vtkIdType i = 0; i < face_ids->GetNumberOfTuples(); ++i)
        values.push_back(face_ids->GetValue(i));

    std::sort(values.begin(), values.end());
    return values;
}

//! @brief 生成自持的属性测试网格，显式准备各类属性以验证有效向量输入。
MeshData makeAttributeMesh()
{
    MeshData mesh = MakeMeshData();
    const auto face_count = mesh.face_vertices_offset_.size() - 1;
    mesh.vertex_attributes_["v_isolation_vector_3"].assign(mesh.vertex_positions_.size() * 3, 1.0);
    mesh.edge_attributes_["e_isolation_vector_3"].assign(mesh.edge_vertices_.size() / 2 * 3, 1.0);
    mesh.face_attributes_["f_isolation_vector_3"].assign(face_count * 3, 1.0);
    mesh.solid_attributes_["s_isolation_vector_3"].assign(mesh.solid_types_.size() * 3, 1.0);
    mesh.face_attributes_["f_isolation_scalar_1"].assign(face_count, 0.5);
    return mesh;
}

//! @brief 仅识别原始边 (4,5) 的查询桩，用不同的全局点 ID 暴露错误端点回退。
class EdgePickIdQuery final : public IMeshIdQuery {
public:
    //! @brief 仅在组件和原始端点均正确时返回稳定边 ID。
    std::optional<Index> findEdgeByEndpoints(Index component_id, Index p0, Index p1) const override
    {
        if (component_id == 7 && std::min(p0, p1) == 4 && std::max(p0, p1) == 5)
            return 42;
        return std::nullopt;
    }

    //! @brief 为端点回退提供非恒等的全局点 ID，避免与稳定边 ID 混淆。
    Index pointGlobalId(Index component_id, Index local_point_id) const override
    {
        return component_id == 7 ? 1000 + local_point_id : -1;
    }
};

} // namespace

TEST_CASE("EdgeSelectorHighlight preserves point identity after solid type filtering", "[mesh-types]")
{
    // 隐藏使用低编号点的四面体，保留使用更高编号点的六面体。
    MeshData mesh;
    mesh.init();
    mesh.vertex_positions_ = { { -2, 0, 0 }, { -1, 0, 0 }, { -2, 1, 0 }, { -2, 0, 1 },
        { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 },
        { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } };
    mesh.solid_types_ = { VTK_TETRA, VTK_HEXAHEDRON };
    mesh.solid_vertices_ = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    mesh.solid_vertices_offset_ = { 0, 4, 12 };
    mesh.solid_faces_offset_ = { 0, 0, 0 };
    mesh.solid_attributes_["s_edge_pick_1"] = { 0.0, 1.0 };
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    // 叠加体标量范围，覆盖内部线框使用压缩点表的提取路径。
    data.setScalarConfig(ScalarDisplayConfig { .attribute = "s_edge_pick_1", .display = std::array { 1.0, 1.0 } });
    REQUIRE(data.setCellTypeVisibility(3, VTK_TETRA, false));
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(data.createSnapshot(MeshRenderStyle::WireframeInternal));
    actor->setRenderStyle(MeshRenderStyle::WireframeInternal);
    MeshActorSelectOp select_op(actor);
    auto* solid_actor = vtkActor::SafeDownCast(&select_op.getSolidActor());
    REQUIRE(solid_actor);
    auto* mapper = vtkPolyDataMapper::SafeDownCast(solid_actor->GetMapper());
    REQUIRE(mapper);
    mapper->Update();
    auto* poly = mapper->GetInput();
    auto* point_ids = vtkIdTypeArray::SafeDownCast(poly->GetPointData()->GetArray("vtkOriginalPointIds"));
    REQUIRE(point_ids);

    // 从真实过滤后的内部线框定位保留体的原始边 (4,5)。
    vtkIdType picked_cell_id = -1;
    for (vtkIdType id = 0; id < poly->GetNumberOfCells(); ++id) {
        auto* cell = poly->GetCell(id);
        const auto p0 = point_ids->GetValue(cell->GetPointId(0));
        const auto p1 = point_ids->GetValue(cell->GetPointId(1));
        if (std::min(p0, p1) == 4 && std::max(p0, p1) == 5) {
            REQUIRE(cell->GetPointId(0) != p0);
            picked_cell_id = id;
            break;
        }
    }
    REQUIRE(picked_cell_id >= 0);
    CHECK(poly->GetNumberOfLines() == 12);

    // 直接注入预拾取结果，覆盖正式单击处理而不依赖屏幕或 GPU 拾取。
    EdgePickIdQuery id_query;
    vtkNew<vtkPartitionedDataSet> highlight_data;
    EdgeSelectorHighlight selector(*renderer, *highlight_data, 0, select_op, 7, &id_query);
    vtkNew<vtkHardwarePicker> picker;
    selector.select(0, 0, picker, solid_actor, picked_cell_id, -1, SelectOp::Toggle);
    CHECK(selector.get().type == ElementEnum::Edge);
    CHECK(selector.get().ids == std::vector<Index> { 42 });
    auto* highlight = vtkPolyData::SafeDownCast(highlight_data->GetPartition(0));
    REQUIRE(highlight);
    REQUIRE(highlight->GetNumberOfCells() == 1);
    std::set<std::array<double, 3>> highlighted_points;
    for (vtkIdType id = 0; id < highlight->GetNumberOfPoints(); ++id) {
        std::array<double, 3> point;
        highlight->GetPoint(id, point.data());
        highlighted_points.insert(point);
    }
    CHECK(highlighted_points == std::set<std::array<double, 3>> { mesh.vertex_positions_[4], mesh.vertex_positions_[5] });
    selector.select(0, 0, picker, solid_actor, picked_cell_id, -1, SelectOp::Toggle);
    CHECK(selector.get().ids.empty());
    CHECK(highlight->GetNumberOfCells() == 0);
}

TEST_CASE("Independent edge visibility preserves face and solid outlines", "[mesh-types]")
{
    auto mesh = makeAttributeMesh();
    auto& edge_range = mesh.edge_attributes_["e_range_1"];
    edge_range.assign(mesh.edge_vertices_.size() / 2, 0.0);
    edge_range[12] = 1.0;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    const auto original = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(original->solid_internal_edges);
    actor->applyDataSnapshot(original);
    MeshActorSelectOp op(actor);
    REQUIRE(original->visible_edges->GetNumberOfLines() > 0);

    AttributeOperator attributes(actor.get());
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor->renderAttribute("e_isolation_vector_3", {});
    auto* glyph = attributes.getGlyph3DMapper();
    glyph->Update();
    const auto all_arrows = glyph->GetInput()->GetNumberOfPoints();
    REQUIRE(all_arrows > 0);

    // 范围只保留独立边 12。用原始端点的中点验证过滤后没有错用第一条边。
    data.setScalarConfig(ScalarDisplayConfig { "e_range_1", { }, std::array { 1.0, 1.0 } });
    actor->applyDataSnapshot(data.createSnapshot());
    auto* edge_glyph = vtkGlyph3D::SafeDownCast(glyph->GetInputAlgorithm());
    REQUIRE(edge_glyph);
    auto* one_edge = vtkPolyData::SafeDownCast(edge_glyph->GetInput());
    REQUIRE(one_edge);
    REQUIRE(one_edge->GetNumberOfPoints() == 1);
    CHECK(one_edge->GetPoint(0)[1] == 1.5);
    data.setScalarConfig(std::nullopt);

    // 关闭 1D 只隐藏独立边和边向量，面、体仍沿用原来的轮廓。
    data.setCellTypeVisibility(1, -1, false);
    const auto hidden = data.createSnapshot();
    actor->applyDataSnapshot(hidden);
    CHECK(hidden->mesh_outputs_rebuilt);
    CHECK(hidden->visible_edges->GetNumberOfLines() == 0);
    CHECK(hidden->original_edges->GetNumberOfLines() == original->visible_edges->GetNumberOfLines());
    CHECK(op.getFaceActor().GetVisibility());
    CHECK(op.getSolidActor().GetVisibility());
    CHECK(vtkActor::SafeDownCast(&op.getFaceActor())->GetProperty()->GetEdgeVisibility());
    CHECK(vtkActor::SafeDownCast(&op.getSolidActor())->GetProperty()->GetEdgeVisibility());
    CHECK(faceIdValues(hidden->visible_faces) == faceIdValues(original->visible_faces));
    CHECK(hidden->solid_surface->GetNumberOfCells() == original->solid_surface->GetNumberOfCells());
    CHECK(hidden->solid_internal_edges == original->solid_internal_edges);
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == 0);

    REQUIRE(data.setCellTypeVisibility(1, -1, true));
    const auto shown = data.createSnapshot();
    actor->applyDataSnapshot(shown);
    CHECK(shown->visible_edges->GetNumberOfLines() == original->visible_edges->GetNumberOfLines());
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == all_arrows);

    // 视口隔离也写入独立边 ID，树的 1D 眼睛可以恢复边和向量。
    data.isolateElements({ 0 }, {});
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK(op.getEdgeActor().GetVisibility());
    CHECK(attributes.getEdgeMapper()->GetInput()->GetNumberOfLines() == 0);
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == 0);
    // 1D 恢复时裁剪仍可能滤掉全部边；取消裁剪后应重新绘制。
    MeshClipPlane clip;
    clip.enabled = true;
    clip.origin = { -1.0e6, 0, 0 };
    data.setClipPlane(clip);
    REQUIRE(data.setCellTypeVisibility(1, -1, true));
    const auto clipped = data.createSnapshot();
    CHECK(clipped->visible_edges->GetNumberOfLines() == 0);
    actor->applyDataSnapshot(clipped);
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == 0);

    // 移动裁剪面，只保留楔体一侧的边。箭头位置须来自原始边的中心。
    clip.origin = { 2.75, 0, 0 };
    clip.normal = { -1, 0, 0 };
    data.setClipPlane(clip);
    const auto partial = data.createSnapshot();
    REQUIRE(partial->visible_edges->GetNumberOfLines() == 9);
    actor->applyDataSnapshot(partial);
    auto* arrows = vtkGlyph3D::SafeDownCast(glyph->GetInputAlgorithm());
    REQUIRE(arrows);
    auto* centers = vtkPolyData::SafeDownCast(arrows->GetInput());
    REQUIRE(centers);
    CHECK(centers->GetNumberOfPoints() == partial->visible_edges->GetNumberOfLines());
    CHECK(centers->GetBounds()[0] >= 2.75);

    data.setClipPlane(nullptr);
    const auto unclipped = data.createSnapshot();
    REQUIRE(unclipped->elements_isolated);
    actor->applyDataSnapshot(unclipped);
    CHECK(op.getEdgeActor().GetVisibility());
    CHECK(unclipped->visible_edges->GetNumberOfLines() == original->visible_edges->GetNumberOfLines());
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == all_arrows);
    data.restoreElements();

    // 换代丢弃旧边 ID，重新生成已经启用的边向量。
    REQUIRE(data.setCellTypeVisibility(1, -1, false));
    actor->applyDataSnapshot(data.createSnapshot());
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto reloaded = data.createSnapshot();
    actor->applyDataSnapshot(reloaded);
    CHECK(data.hiddenCellTypeCounts(1).empty());
    CHECK(reloaded->visible_edges->GetNumberOfLines() == original->visible_edges->GetNumberOfLines());
    REQUIRE(glyph->GetNumberOfInputConnections(0) == 1);
    glyph->Update();
    CHECK(glyph->GetInput()->GetNumberOfPoints() == all_arrows);
}

//! @brief 裁剪和隔离保留相同单元时，各域箭头共用相同输入。全裁剪后没有残留箭头。
TEST_CASE("Vector inputs follow retained points and cells across clipping and isolation", "[mesh-types][visibility]")
{
    auto mesh = makeAttributeMesh();
    const std::pair<const char*, int> cases[] = {
        { "v_isolation_vector_3", 6 }, { "e_isolation_vector_3", 9 },
        { "f_isolation_vector_3", 2 }, { "s_isolation_vector_3", 1 }
    };
    for (const auto& [name, count] : cases) {
        CAPTURE(name);
        MeshPipelineData data;
        data.loadModelData(MakeMeshDataVtk(mesh));
        vtkNew<vtkRenderer> renderer;
        MeshActor actor(renderer);
        actor.applyDataSnapshot(data.createSnapshot());
        actor.setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
        actor.renderAttribute(name, { { "glyph_scale", 0.25 } });
        auto* mapper = AttributeOperator(&actor).getGlyph3DMapper();
        auto* glyph = vtkGlyph3D::SafeDownCast(mapper->GetInputAlgorithm());
        REQUIRE(glyph);
        auto* original = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(original);
        const auto original_count = original->GetNumberOfPoints();
        REQUIRE(original_count > count);

        // 只保留楔体一侧的网格，隔离同一批单元并恢复独立边不应重复生成箭头。
        MeshClipPlane clip { true, { 2.75, 0, 0 }, { -1, 0, 0 } };
        data.setClipPlane(clip);
        actor.applyDataSnapshot(data.createSnapshot());
        const vtkSmartPointer<vtkPolyData> clipped = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(clipped);
        CHECK(clipped->GetNumberOfPoints() == count);
        CHECK(clipped->GetBounds()[0] >= 2.75);
        data.isolateElements({ 1, 2 }, { 1 });
        REQUIRE(data.setCellTypeVisibility(1, -1, true));
        actor.applyDataSnapshot(data.createSnapshot());
        CHECK(glyph->GetInput() == clipped.GetPointer());
        data.restoreElements();
        actor.applyDataSnapshot(data.createSnapshot());
        CHECK(glyph->GetInput() == clipped.GetPointer());

        clip.origin = { 10, 0, 0 };
        data.setClipPlane(clip);
        actor.applyDataSnapshot(data.createSnapshot());
        mapper->Update();
        CHECK(mapper->GetInput()->GetNumberOfCells() == 0);
        data.setClipPlane(nullptr);
        actor.applyDataSnapshot(data.createSnapshot());
        auto* restored = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(restored);
        CHECK(restored->GetNumberOfPoints() == original_count);
        CHECK(glyph->GetScaleFactor() == 0.25);
    }
}

//! @brief 显示范围切换到同样数量的其他面时，按原始 ID 而非数量更新中心和向量。
TEST_CASE("Face vectors follow retained IDs across equal sized scalar ranges", "[mesh-types][scalar-range]")
{
    auto mesh = makeAttributeMesh();
    mesh.face_attributes_["f_isolation_scalar_1"] = { 0, 1, 2, 3, 4 };
    for (int i = 0; i < 5; ++i)
        mesh.face_attributes_["f_isolation_vector_3"][3 * i] = i + 1;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    MeshActor actor(renderer);
    actor.applyDataSnapshot(data.createSnapshot());
    actor.setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor.renderAttribute("f_isolation_vector_3", { });
    AttributeOperator attributes(&actor);
    auto* glyph = vtkGlyph3D::SafeDownCast(attributes.getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(glyph);
    const auto all = attributes.getFaceGlyphInput("f_isolation_vector_3");
    REQUIRE(all);
    REQUIRE(all->GetPointData()->GetVectors() == attributes.getFaceCellData()->GetArray("f_isolation_vector_3"));
    for (int first : { 0, 1 }) {
        data.setScalarConfig(ScalarDisplayConfig { .attribute = "f_isolation_scalar_1",
            .display = std::array { double(first), double(first + 1) } });
        actor.applyDataSnapshot(data.createSnapshot());
        auto* input = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(input);
        REQUIRE(input->GetNumberOfPoints() == 2);
        for (int i = 0; i < 2; ++i) {
            CHECK(input->GetPointData()->GetVectors()->GetComponent(i, 0) == first + i + 1);
            CHECK(input->GetPoint(i)[0] == all->GetPoint(first + i)[0]);
        }
    }
    // 逐面隐藏得到相同的两个面时，保留当前输入。
    const vtkSmartPointer<vtkDataObject> retained = glyph->GetInput();
    data.setScalarConfig(std::nullopt);
    REQUIRE(data.hideFaces({ 0, 3, 4 }));
    actor.applyDataSnapshot(data.createSnapshot());
    CHECK(glyph->GetInput() == retained.GetPointer());
}

TEST_CASE("Other 2D records use their own filter and leave independent edges alone", "[mesh-types]")
{
    MeshData mesh;
    // 点 3、4 只属于退化记录，点 1 同时属于退化记录、正常面和独立边。
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 3, 0, 0 }, { 3, 1, 0 } };
    mesh.face_vertices_ = { 3, 4, 1, 0, 1, 2 };
    mesh.face_vertices_offset_ = { 0, 0, 1, 3, 6 };
    mesh.edge_vertices_ = { 1, 2 };
    mesh.face_attributes_["f_vector_3"].assign(12, 1.0);
    mesh.vertex_attributes_["v_vector_3"].assign(15, 1.0);
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));

    // “其他”保留原始面 ID，只有实际的三角面产生箭头。
    vtkNew<vtkRenderer> renderer;
    MeshActor actor(renderer);
    const auto original = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    CHECK_FALSE(original->solid_internal_edges);
    CHECK(faceIdValues(original->visible_faces) == std::vector<vtkIdType> { 0, 1, 2, 3 });
    actor.applyDataSnapshot(original);
    actor.setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor.renderAttribute("f_vector_3", { });
    auto* mapper = AttributeOperator(&actor).getGlyph3DMapper();
    mapper->Update();
    const auto arrow_cells = mapper->GetInput()->GetNumberOfCells();
    REQUIRE(arrow_cells > 0);
    auto* glyph = vtkGlyph3D::SafeDownCast(mapper->GetInputAlgorithm());
    REQUIRE(glyph);
    const vtkSmartPointer<vtkDataObject> triangle_input = glyph->GetInput();

    // 不足三个点的三条记录共用“其他”，三角形和独立边各自保留原始身份。
    data.setCellTypeVisibility(2, VTK_EMPTY_CELL, false);
    auto snapshot = data.createSnapshot();
    CHECK(faceIdValues(snapshot->visible_faces) == std::vector<vtkIdType> { 3 });
    actor.applyDataSnapshot(snapshot);
    mapper->Update();
    CHECK(glyph->GetInput() == triangle_input.GetPointer());
    CHECK(mapper->GetInput()->GetNumberOfCells() == arrow_cells);
    CHECK(snapshot->visible_edges->GetNumberOfLines() == 1);
    data.setCellTypeVisibility(2, -1, false);
    CHECK(data.createSnapshot()->visible_faces->GetNumberOfCells() == 0);
    data.setCellTypeVisibility(2, VTK_EMPTY_CELL, true);
    snapshot = data.createSnapshot();
    CHECK(faceIdValues(snapshot->visible_faces) == std::vector<vtkIdType> { 0, 1, 2 });
    actor.applyDataSnapshot(snapshot);
    mapper->Update();
    CHECK(mapper->GetInput()->GetNumberOfCells() == 0);
    CHECK(snapshot->visible_edges->GetNumberOfLines() == 1);

    // 全框穿透只命中独立边的两个端点。
    vtkNew<vtkPlanes> frustum;
    frustum->SetBounds(-1, 4, -1, 2, -1, 1);
    const auto hits = area_pick::penetratingPickPoints(frustum, snapshot->original_faces->GetPoints(),
        *snapshot->selectable_points, nullptr);
    CHECK(hits.size() == 2);
    CHECK(hits.contains(1));
    CHECK(hits.contains(2));

    // 隔离正常面后再打开“其他”，仍只有一个面箭头和三个点箭头。
    data.isolateElements({ 3 }, {});
    actor.applyDataSnapshot(data.createSnapshot());
    REQUIRE(data.setCellTypeVisibility(2, VTK_EMPTY_CELL, true));
    actor.applyDataSnapshot(data.createSnapshot());
    mapper->Update();
    CHECK(mapper->GetInput()->GetNumberOfCells() == arrow_cells);
    const auto point_input = AttributeOperator(&actor).getPointGlyphInput("v_vector_3");
    REQUIRE(point_input);
    CHECK(point_input->GetNumberOfPoints() == 3);
}

TEST_CASE("Mesh reload clears hidden original cell IDs in every dimension", "[mesh-types]")
{
    auto mesh = MakeMeshData();
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto original = data.createSnapshot();
    REQUIRE(data.setCellTypeVisibility(1, -1, false));
    REQUIRE(data.setCellTypeVisibility(2, VTK_TRIANGLE, false));
    REQUIRE(data.setCellTypeVisibility(3, VTK_WEDGE, false));
    const auto hidden = data.createSnapshot();
    CHECK(hidden->visible_edges->GetNumberOfCells() == 0);
    CHECK(faceIdValues(hidden->visible_faces) == std::vector<vtkIdType> { 0, 3 });
    CHECK(hidden->clipped_solids->GetNumberOfCells() == 1);

    // 重复隐藏和无匹配操作都不应触发下一次重建。
    CHECK_FALSE(data.setCellTypeVisibility(2, VTK_TRIANGLE, false));
    CHECK_FALSE(data.setCellTypeVisibility(3, VTK_PYRAMID, true));
    const auto repeated = data.createSnapshot();
    CHECK_FALSE(repeated->mesh_outputs_rebuilt);

    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto reloaded = data.createSnapshot();
    for (int dimension : { 1, 2, 3 })
        CHECK(data.hiddenCellTypeCounts(dimension).empty());
    // 旧快照仍保留重载前的可见单元及原始身份。
    CHECK(repeated->visible_edges->GetNumberOfCells() == 0);
    CHECK(faceIdValues(repeated->visible_faces) == std::vector<vtkIdType> { 0, 3 });
    auto* ids = vtkIdTypeArray::SafeDownCast(repeated->clipped_solids->GetCellData()->GetArray("vtkOriginalCellIds"));
    REQUIRE(ids);
    REQUIRE(ids->GetNumberOfValues() == 1);
    CHECK(ids->GetValue(0) == 0);
    CHECK(reloaded->visible_edges->GetNumberOfCells() == original->visible_edges->GetNumberOfCells());
    CHECK(faceIdValues(reloaded->visible_faces) == faceIdValues(original->visible_faces));
    CHECK(reloaded->solid_surface->GetNumberOfCells() == original->solid_surface->GetNumberOfCells());
}

TEST_CASE("Mesh cell types compose with manual hiding, clipping, IDs and vector display", "[mesh-types]")
{
    // 六面体和金字塔共享一个四边形面，过滤后必须重新暴露该面。
    MeshData mesh;
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 },
        { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 }, { 0.5, 0.5, 2 } };
    mesh.face_vertices_ = { 0, 1, 2, 0, 1, 2, 3, 4, 5, 8 };
    mesh.face_vertices_offset_ = { 0, 3, 7, 10 };
    mesh.solid_types_ = { 12, 14 };
    mesh.solid_vertices_ = { 0, 1, 2, 3, 4, 5, 6, 7, 4, 5, 6, 7, 8 };
    mesh.solid_vertices_offset_ = { 0, 8, 13 };
    mesh.solid_faces_offset_ = { 0, 0, 0 };
    mesh.solid_attributes_["s_vector_3"] = { 1, 0, 0, 0, 2, 0 };
    mesh.solid_attributes_["s_scalar_1"] = { 1, 2 };
    mesh.face_attributes_["f_scalar_1"] = { 0, 1, 2 };
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto original = data.createSnapshot();
    REQUIRE(original->solid_surface->GetNumberOfCells() == 9);
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(original);
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor->renderAttribute("s_vector_3", { });
    AttributeOperator attribute(actor.get());
    attribute.getGlyph3DMapper()->Update();
    const auto original_glyph_cells = attribute.getGlyph3DMapper()->GetInput()->GetNumberOfCells();
    REQUIRE(original_glyph_cells > 0);

    data.hideFaces({ 0 });
    data.setCellTypeVisibility(2, 5, false);
    data.setCellTypeVisibility(3, 14, false);
    const auto filtered = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(filtered->solid_internal_edges);
    CHECK(faceIdValues(filtered->visible_faces) == std::vector<vtkIdType> { 1 });
    CHECK(filtered->solid_surface->GetNumberOfCells() == 6);
    CHECK(filtered->solid_internal_edges->GetNumberOfCells() == 12);
    auto* solid_ids = vtkIdTypeArray::SafeDownCast(filtered->solid_surface->GetCellData()->GetArray("vtkOriginalCellIds"));
    REQUIRE(solid_ids);
    for (vtkIdType id = 0; id < solid_ids->GetNumberOfTuples(); ++id)
        CHECK(solid_ids->GetValue(id) == 0);
    actor->applyDataSnapshot(filtered);
    auto glyph_input = attribute.getSolidGlyphInput("s_vector_3");
    REQUIRE(glyph_input->GetNumberOfPoints() == 1);
    CHECK(glyph_input->GetPointData()->GetVectors()->GetComponent(0, 0) == 1);
    attribute.getGlyph3DMapper()->Update();
    CHECK(attribute.getGlyph3DMapper()->GetInput()->GetNumberOfCells() * 2 == original_glyph_cells);

    // 面显隐和面范围不会替换体箭头输入。
    auto* glyph = vtkGlyph3D::SafeDownCast(attribute.getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(glyph);
    const vtkSmartPointer<vtkDataObject> retained_input = glyph->GetInput();
    REQUIRE(retained_input);
    data.setCellTypeVisibility(2, 5, true);
    const auto faces_restored = data.createSnapshot();
    actor->applyDataSnapshot(faces_restored);
    CHECK(glyph->GetInput() == retained_input.GetPointer());
    CHECK(faceIdValues(faces_restored->visible_faces) == std::vector<vtkIdType> { 0, 1, 2 });

    data.setScalarConfig(ScalarDisplayConfig { .attribute = "f_scalar_1", .display = std::array { 0.0, 0.0 } });
    const auto face_range = data.createSnapshot();
    CHECK(faceIdValues(face_range->visible_faces) == std::vector<vtkIdType> { 0 });
    actor->applyDataSnapshot(face_range);
    CHECK(glyph->GetInput() == retained_input.GetPointer());

    // 只命中已隐藏体的体标量范围应让箭头消失；解除范围后恢复。
    data.setScalarConfig(ScalarDisplayConfig { .attribute = "s_scalar_1", .display = std::array { 2.0, 2.0 } });
    actor->applyDataSnapshot(data.createSnapshot());
    attribute.getGlyph3DMapper()->Update();
    CHECK(attribute.getGlyph3DMapper()->GetInput()->GetNumberOfCells() == 0);
    data.setScalarConfig(std::nullopt);
    actor->applyDataSnapshot(data.createSnapshot());
    attribute.getGlyph3DMapper()->Update();
    CHECK(attribute.getGlyph3DMapper()->GetInput()->GetNumberOfCells() * 2 == original_glyph_cells);

    MeshClipPlane clip;
    clip.enabled = true;
    clip.origin = { -1.0e6, 0, 0 };
    data.setClipPlane(clip);
    const auto clipped = data.createSnapshot();
    CHECK(clipped->solid_surface->GetNumberOfCells() == 0);
    CHECK(clipped->solid_internal_edges == filtered->solid_internal_edges);
    // 体箭头也遵守视口裁剪，裁掉的体没有箭头。
    actor->applyDataSnapshot(clipped);
    attribute.getGlyph3DMapper()->Update();
    CHECK(attribute.getGlyph3DMapper()->GetInput()->GetNumberOfCells() == 0);
    data.setClipPlane(nullptr);
    data.setCellTypeVisibility(3, -1, false);
    const auto empty = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(empty->solid_internal_edges);
    CHECK(empty->solid_surface->GetNumberOfCells() == 0);
    CHECK(empty->solid_internal_edges->GetNumberOfCells() == 0);
    // 保留后一个体单元，防止提取器把原始体 ID 覆盖为从零开始的新下标。
    data.setCellTypeVisibility(3, 14, true);
    const auto pyramid = data.createSnapshot();
    REQUIRE(pyramid->solid_surface->GetNumberOfCells() == 5);
    solid_ids = vtkIdTypeArray::SafeDownCast(pyramid->solid_surface->GetCellData()->GetArray("vtkOriginalCellIds"));
    REQUIRE(solid_ids);
    for (vtkIdType id = 0; id < solid_ids->GetNumberOfTuples(); ++id)
        CHECK(solid_ids->GetValue(id) == 1);
    // 类型过滤只更新可见数据，不能重放标量策略来抢占窗口共享颜色表。
    vtkNew<vtkScalarBarActor> scalar_bar;
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyScalar>(scalar_bar));
    actor->renderAttribute("s_scalar_1", { });
    REQUIRE(scalar_bar->GetVisibility());
    scalar_bar->SetVisibility(false);
    actor->applyDataSnapshot(pyramid);
    CHECK_FALSE(scalar_bar->GetVisibility());
    data.restoreElements();
    const auto restored = data.createSnapshot();
    CHECK(restored->solid_surface->GetNumberOfCells() == 9);
    CHECK(faceIdValues(restored->visible_faces) == std::vector<vtkIdType> { 0, 1, 2 });
    // 新结果不得改写已发布快照或原始模型数据。
    CHECK(filtered->solid_surface->GetNumberOfCells() == 6);
    CHECK(original->original_solids->GetNumberOfCells() == 2);
    CHECK(mesh.solid_types_ == std::vector<unsigned char> { 12, 14 });
}

TEST_CASE("Cell vector filtering preserves precision and overall visibility", "[mesh-types]")
{
    MeshData mesh = makeAttributeMesh();
    for (auto& point : mesh.vertex_positions_)
        point[0] += 10000000.0;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(data.createSnapshot());
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor->renderAttribute("s_isolation_vector_3", { });
    AttributeOperator attribute(actor.get());
    const auto original_centers = attribute.getSolidGlyphInput("s_isolation_vector_3");
    double original_center[3];
    original_centers->GetPoint(0, original_center);
    REQUIRE(original_center[0] == 10000000.5);
    attribute.getGlyph3DMapper()->Update();
    auto original_glyph = vtkSmartPointer<vtkPolyData>::New();
    original_glyph->ShallowCopy(attribute.getGlyph3DMapper()->GetInput());
    REQUIRE(original_glyph->GetNumberOfPoints() > 0);

    // 隐藏样式下更新类型仍需重建箭头，但不得打开绘制开关。
    actor->setRenderStyle(MeshRenderStyle::Hidden);
    data.setCellTypeVisibility(3, 13, false);
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK_FALSE(attribute.getGlyph3DActor()->GetVisibility());
    const auto filtered_centers = attribute.getSolidGlyphInput("s_isolation_vector_3");
    double filtered_center[3];
    filtered_centers->GetPoint(0, filtered_center);
    CHECK(filtered_center[0] == original_center[0]);
    CHECK(filtered_centers->GetPoints()->GetDataType() == original_centers->GetPoints()->GetDataType());
    attribute.getGlyph3DMapper()->Update();
    auto* filtered_glyph = attribute.getGlyph3DMapper()->GetInput();
    REQUIRE(filtered_glyph->GetNumberOfPoints() * 2 == original_glyph->GetNumberOfPoints());
    // 过滤另一个体时，保留体的整支箭头几何必须保持不变。
    for (vtkIdType id = 0; id < filtered_glyph->GetNumberOfPoints(); ++id) {
        double before[3], after[3];
        original_glyph->GetPoint(id, before);
        filtered_glyph->GetPoint(id, after);
        CHECK(std::equal(before, before + 3, after));
    }
    actor->setRenderStyle(MeshRenderStyle::Face);
    CHECK(attribute.getGlyph3DActor()->GetVisibility());

    // 源网格换代清空旧隐藏 ID，同名箭头移动到新中心并沿用缩放。
    const double old_min_x = filtered_glyph->GetBounds()[0];
    auto* old_glyph = vtkGlyph3D::SafeDownCast(attribute.getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(old_glyph);
    const double old_scale = old_glyph->GetScaleFactor();
    for (auto& point : mesh.vertex_positions_) {
        point[0] += 16.0;
        point[1] *= 2.0;
    }
    data.loadModelData(MakeMeshDataVtk(mesh));
    actor->applyDataSnapshot(data.createSnapshot());
    attribute.getGlyph3DMapper()->Update();
    auto* reloaded_glyph = attribute.getGlyph3DMapper()->GetInput();
    REQUIRE(reloaded_glyph);
    REQUIRE(reloaded_glyph->GetNumberOfPoints() == original_glyph->GetNumberOfPoints());
    CHECK(reloaded_glyph->GetBounds()[0] == old_min_x + 16.0);
    auto* new_glyph = vtkGlyph3D::SafeDownCast(attribute.getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(new_glyph);
    CHECK(new_glyph->GetScaleFactor() == old_scale);
    data.setVisibility(false);
    data.restoreElements();
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK_FALSE(attribute.getGlyph3DActor()->GetVisibility());
    attribute.getGlyph3DMapper()->Update();
    CHECK(attribute.getGlyph3DMapper()->GetInput()->GetNumberOfPoints() == original_glyph->GetNumberOfPoints());

    // 同名属性必须仍为三分量；删除或变为标量都要断开旧箭头。
    SECTION("vector removed") { mesh.solid_attributes_.erase("s_isolation_vector_3"); }
    SECTION("vector replaced by scalar") { mesh.solid_attributes_["s_isolation_vector_3"].assign(mesh.solid_types_.size(), 1.0); }
    data.loadModelData(MakeMeshDataVtk(mesh));
    data.setVisibility(true);
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK_FALSE(attribute.getGlyph3DActor()->GetVisibility());
    CHECK(attribute.getGlyph3DMapper()->GetNumberOfInputConnections(0) == 0);
}

//! @brief 整组显隐只替换目标维度的隐藏记录，整体关闭后只恢复指定维度。
TEST_CASE("Whole dimension visibility replaces only the targeted hidden IDs", "[mesh-types]")
{
    auto mesh = MakeMeshData();
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    for (int dimension : { 1, 2, 3 }) {
        CAPTURE(dimension);
        data.setVisibility(false);
        REQUIRE(data.setCellTypeVisibility(dimension, -1, true));
        const auto only = data.createSnapshot();
        CHECK(only->visible);
        CHECK(only->visible_edges->GetNumberOfCells() == (dimension == 1 ? only->original_edges->GetNumberOfCells() : 0));
        CHECK(only->visible_faces->GetNumberOfCells() == (dimension == 2 ? 5 : 0));
        CHECK(only->clipped_solids->GetNumberOfCells() == (dimension == 3 ? 2 : 0));

        // 已经手动隐藏的面、体应被整组覆盖，重复请求不触发重建。
        if (dimension == 2)
            REQUIRE(data.hideFaces({ 1 }));
        if (dimension == 3)
            REQUIRE(data.hideSolids({ 0 }));
        REQUIRE(data.setCellTypeVisibility(dimension, -1, false));
        const auto hidden = data.createSnapshot();
        CHECK(hidden->visible_edges->GetNumberOfCells() == 0);
        CHECK(hidden->visible_faces->GetNumberOfCells() == 0);
        CHECK(hidden->clipped_solids->GetNumberOfCells() == 0);
        CHECK_FALSE(data.setCellTypeVisibility(dimension, -1, false));
        CHECK_FALSE(data.createSnapshot()->mesh_outputs_rebuilt);

        REQUIRE(data.setCellTypeVisibility(dimension, -1, true));
        const auto shown = data.createSnapshot();
        CHECK(shown->visible_edges->GetNumberOfCells() == only->visible_edges->GetNumberOfCells());
        CHECK(shown->visible_faces->GetNumberOfCells() == only->visible_faces->GetNumberOfCells());
        CHECK(shown->clipped_solids->GetNumberOfCells() == only->clipped_solids->GetNumberOfCells());
        CHECK_FALSE(data.setCellTypeVisibility(dimension, -1, true));
        CHECK_FALSE(data.createSnapshot()->mesh_outputs_rebuilt);
    }
}

TEST_CASE("Tree batches and viewport face commands share hidden original IDs", "[mesh-types]")
{
    auto mesh = MakeMeshData();
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));

    SECTION("showing triangles restores the manually hidden triangle only")
    {
        REQUIRE(data.hideFaces({ 0, 1 }));
        REQUIRE(data.setCellTypeVisibility(2, VTK_TRIANGLE, true));
        const auto visible = data.createSnapshot();
        CHECK(faceIdValues(visible->visible_faces) == std::vector<vtkIdType> { 1, 2, 3, 4 });
    }

    SECTION("one selected face can be recovered from a batch hide")
    {
        REQUIRE(data.setCellTypeVisibility(2, VTK_TRIANGLE, false));
        REQUIRE(data.showFaces({ 2 }));
        const auto visible = data.createSnapshot();
        CHECK(faceIdValues(visible->visible_faces) == std::vector<vtkIdType> { 0, 2, 3 });
        CHECK_FALSE(data.showFaces({ 2 }));
        CHECK_FALSE(data.createSnapshot()->mesh_outputs_rebuilt);
    }

    SECTION("only the requested type reappears from a hidden mesh")
    {
        data.setVisibility(false);
        CHECK_FALSE(data.setCellTypeVisibility(3, VTK_PYRAMID, true));
        CHECK_FALSE(data.isVisibilityEnabled());
        REQUIRE(data.setCellTypeVisibility(2, VTK_TRIANGLE, true));
        const auto shown = data.createSnapshot();
        CHECK(shown->visible);
        CHECK(faceIdValues(shown->visible_faces) == std::vector<vtkIdType> { 1, 2, 4 });
        CHECK(shown->visible_edges->GetNumberOfCells() == 0);
        CHECK(shown->solid_surface->GetNumberOfCells() == 0);
        data.restoreElements();
        const auto restored = data.createSnapshot();
        for (int dimension : { 1, 2, 3 })
            CHECK(data.hiddenCellTypeCounts(dimension).empty());
        CHECK(faceIdValues(restored->visible_faces) == std::vector<vtkIdType> { 0, 1, 2, 3, 4 });
        CHECK(restored->visible_edges->GetNumberOfCells() == restored->original_edges->GetNumberOfCells());
        CHECK(restored->solid_surface->GetNumberOfCells() > 0);
    }

}

TEST_CASE("Point vectors follow retained cells and keep shared points once", "[mesh-types]")
{
    MeshData mesh;
    mesh.init();
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 2, 0, 0 } };
    mesh.vertex_attributes_["v_visibility_3"] = { 1, 0, 0, 2, 0, 0, 3, 0, 0, 4, 0, 0, 5, 0, 0 };
    bool point_only = false;
    SECTION("shared points in a mixed mesh")
    {
        mesh.edge_vertices_ = { 0, 4 };
        mesh.face_vertices_ = { 0, 1, 2 };
        mesh.face_vertices_offset_ = { 0, 3 };
        mesh.solid_types_ = { VTK_TETRA };
        mesh.solid_vertices_ = { 0, 1, 2, 3 };
        mesh.solid_vertices_offset_ = { 0, 4 };
        mesh.solid_faces_offset_ = { 0, 0 };
    }
    SECTION("point-only mesh") { point_only = true; }

    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(data.createSnapshot());
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor->renderAttribute("v_visibility_3", { });
    auto* mapper = AttributeOperator(actor.get()).getGlyph3DMapper();
    const auto values = [&] {
        auto* glyph = vtkGlyph3D::SafeDownCast(mapper->GetInputAlgorithm());
        REQUIRE(glyph);
        auto* input = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(input);
        auto* vectors = input->GetPointData()->GetVectors();
        REQUIRE(vectors);
        std::vector<double> result;
        for (vtkIdType i = 0; i < input->GetNumberOfPoints(); ++i)
            result.push_back(vectors->GetComponent(i, 0));
        return result;
    };
    REQUIRE(values() == std::vector<double> { 1, 2, 3, 4, 5 });
    if (point_only) {
        CHECK_FALSE(data.setCellTypeVisibility(2, -1, false));
        CHECK(values() == std::vector<double> { 1, 2, 3, 4, 5 });
        return;
    }

    auto* glyph = vtkGlyph3D::SafeDownCast(mapper->GetInputAlgorithm());
    REQUIRE(glyph);
    const vtkSmartPointer<vtkDataObject> all_points = glyph->GetInput();
    REQUIRE(data.hideFaces({ 0 }));
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK(values() == std::vector<double> { 1, 2, 3, 4, 5 });
    CHECK(glyph->GetInput() == all_points.GetPointer());
    REQUIRE(data.setCellTypeVisibility(3, VTK_TETRA, false));
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK(values() == std::vector<double> { 1, 5 });
    REQUIRE(data.setCellTypeVisibility(1, -1, false));
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK(values().empty());
    REQUIRE(data.showFaces({ 0 }));
    actor->applyDataSnapshot(data.createSnapshot());
    CHECK(values() == std::vector<double> { 1, 2, 3 });
}

//! @brief 四个四面体共用的内部点只生成一个箭头，孤立点和范围外单元独占的点不生成箭头。
TEST_CASE("Point vectors include interior points of retained volumes", "[mesh-types][scalar-range]")
{
    MeshData mesh;
    mesh.init();
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 },
        { 0.25, 0.25, 0.25 }, { 2, 2, 2 } };
    mesh.solid_types_.assign(4, VTK_TETRA);
    mesh.solid_vertices_ = { 0, 1, 2, 4, 0, 1, 4, 3, 0, 4, 2, 3, 4, 1, 2, 3 };
    mesh.solid_vertices_offset_ = { 0, 4, 8, 12, 16 };
    mesh.solid_faces_offset_.assign(5, 0);
    mesh.solid_attributes_["range"] = { 0, 1, 1, 1 };
    mesh.vertex_attributes_["vectors"] = { 1, 0, 0, 2, 0, 0, 3, 0, 0, 4, 0, 0, 5, 0, 0, 6, 0, 0 };
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    MeshActor actor(renderer);
    actor.applyDataSnapshot(data.createSnapshot());
    actor.setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor.renderAttribute("vectors", { });
    auto* glyph = vtkGlyph3D::SafeDownCast(AttributeOperator(&actor).getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(glyph);
    auto* all = vtkPolyData::SafeDownCast(glyph->GetInput());
    REQUIRE(all);
    REQUIRE(all->GetNumberOfPoints() == 5);
    CHECK(all->GetPointData()->GetVectors()->GetComponent(4, 0) == 5);
    data.setScalarConfig(ScalarDisplayConfig { "range", { }, std::array { 0.0, 0.0 } });
    actor.applyDataSnapshot(data.createSnapshot());
    auto* kept = vtkPolyData::SafeDownCast(glyph->GetInput());
    REQUIRE(kept);
    REQUIRE(kept->GetNumberOfPoints() == 4);
    CHECK(kept->GetPointData()->GetVectors()->GetComponent(3, 0) == 5);
}

TEST_CASE("Scalar coloring uses the first point edge face or solid attribute by name", "[scalar-range]")
{
    auto mesh = makeAttributeMesh();
    mesh.vertex_attributes_["shared"].assign(mesh.vertex_positions_.size(), 10.0);
    mesh.edge_attributes_["shared"].assign(mesh.edge_vertices_.size() / 2, 20.0);
    mesh.face_attributes_["shared"].assign(mesh.face_vertices_offset_.size() - 1, 30.0);
    mesh.solid_attributes_["shared"].assign(mesh.solid_types_.size(), 40.0);
    int first = 0;
    SECTION("Point takes precedence") { }
    SECTION("Edge takes precedence after point is absent") { first = 1; }
    SECTION("Face takes precedence after point and edge are absent") { first = 2; }
    SECTION("Solid remains after other domains are absent") { first = 3; }
    if (first > 0)
        mesh.vertex_attributes_.erase("shared");
    if (first > 1)
        mesh.edge_attributes_.erase("shared");
    if (first > 2)
        mesh.face_attributes_.erase("shared");

    FaceHidingEnv env(std::move(mesh));
    AttributeOperator op(env.actor.get());
    AttriRenderStrategyScalar strategy;
    strategy.render(op, "shared", { });
    auto* mapper = first == 1 ? op.getEdgeMapper() : first == 3 ? op.getSolidMapper()
                                                                : op.getFaceMapper();
    CHECK(mapper->GetScalarVisibility());
    CHECK(mapper->GetScalarRange()[0] == 10.0 * (first + 1));
    CHECK(mapper->GetScalarRange()[1] == 10.0 * (first + 1));
    auto* values = first == 0 ? op.getFacePointData()->GetScalars() : first == 1 ? op.getEdgeCellData()->GetScalars()
        : first == 2                                                             ? op.getFaceCellData()->GetScalars()
                                                                                 : op.getSolidCellData()->GetScalars();
    REQUIRE(values);
    CHECK(std::string(values->GetName()) == "shared");
}

TEST_CASE("Scalar range rejects invalid strategy mapping without clearing active coloring", "[scalar-range]")
{
    FaceHidingEnv env(makeAttributeMesh());
    AttributeOperator op(env.actor.get());
    AttriRenderStrategyScalar strategy;
    strategy.render(op, "f_isolation_scalar_1", { { "scalar_range", std::vector<double> { -2.0, 2.0 } } });
    REQUIRE(op.getFaceCellData()->GetScalars());
    for (const auto& invalid : { std::any(2.0), std::any(std::vector<double> { 1.0 }),
             std::any(std::vector<double> { 2.0, 1.0 }),
             std::any(std::vector<double> { 0.0, std::numeric_limits<double>::infinity() }) }) {
        CHECK_NOTHROW(strategy.render(op, "f_isolation_scalar_1", { { "scalar_range", invalid } }));
        CHECK(op.getFaceCellData()->GetScalars());
        CHECK(op.getFaceMapper()->GetScalarVisibility());
        CHECK(op.getFaceMapper()->GetScalarRange()[0] == -2.0);
        CHECK(op.getFaceMapper()->GetScalarRange()[1] == 2.0);
    }
}

TEST_CASE("FaceHideFilter preserves global cell attributes across mixed cell categories")
{
    vtkNew<vtkPolyData> input;
    vtkNew<vtkPoints> points;
    for (vtkIdType id = 0; id < 8; ++id)
        points->InsertNextPoint(static_cast<double>(id % 4), static_cast<double>(id / 4), 0.0);
    input->SetPoints(points);

    // 每类放两个单元，并用不同的属性值识别各分类及分类内的单元顺序。
    vtkNew<vtkCellArray> verts;
    vtkNew<vtkCellArray> lines;
    vtkNew<vtkCellArray> polys;
    vtkNew<vtkCellArray> strips;
    for (vtkIdType id = 0; id < 2; ++id) {
        const vtkIdType cell_points[] = { id, id + 2, id + 4, id + 6 };
        verts->InsertNextCell(1, cell_points);
        lines->InsertNextCell(2, cell_points);
        polys->InsertNextCell(3, cell_points);
        strips->InsertNextCell(4, cell_points);
    }
    input->SetVerts(verts);
    input->SetLines(lines);
    input->SetPolys(polys);
    input->SetStrips(strips);
    vtkNew<vtkIdTypeArray> original_ids;
    original_ids->SetName("OriginalCellIds");
    vtkNew<vtkDoubleArray> values;
    values->SetName("CellValues");
    values->SetNumberOfComponents(2);
    for (vtkIdType id = 0; id < 8; ++id) {
        original_ids->InsertNextValue(id);
        values->InsertNextTuple2(100.0 + static_cast<double>(id), 0.25 + static_cast<double>(id));
    }
    input->GetCellData()->AddArray(original_ids);
    input->GetCellData()->AddArray(values);

    std::vector<vtkIdType> hidden_ids;
    std::vector<vtkIdType> expected_ids;
    SECTION("Each category retains one cell")
    {
        hidden_ids = { 0, 2, 4, 6 };
        expected_ids = { 1, 3, 5, 7 };
    }
    SECTION("Leading categories are entirely removed")
    {
        hidden_ids = { 0, 1, 2, 3 };
        expected_ids = { 4, 5, 6, 7 };
    }
    SECTION("Only vertices remain")
    {
        hidden_ids = { 2, 3, 4, 5, 6, 7 };
        expected_ids = { 0, 1 };
    }
    SECTION("All cells are removed")
    {
        hidden_ids = { 0, 1, 2, 3, 4, 5, 6, 7 };
        expected_ids = { };
    }
    SECTION("Invalid hidden ids still preserve every cell")
    {
        hidden_ids = { -1, 8 };
        expected_ids = { 0, 1, 2, 3, 4, 5, 6, 7 };
    }

    vtkNew<vtkIdTypeArray> hidden;
    for (const auto id : hidden_ids)
        hidden->InsertNextValue(id);
    vtkNew<FaceHideFilter> filter;
    filter->SetInputData(input);
    filter->SetHiddenCellIds(hidden);
    filter->Update();

    // 检查属性类型、元组数量、原始身份及对应单元类型，不能只比较排序后的属性集合。
    const auto check_attributes = [&](const std::vector<vtkIdType>& expected) {
        auto* output = filter->GetOutput();
        const auto count = static_cast<vtkIdType>(expected.size());
        REQUIRE(output->GetNumberOfCells() == count);
        auto* output_ids = vtkIdTypeArray::SafeDownCast(output->GetCellData()->GetArray("OriginalCellIds"));
        auto* output_values = vtkDoubleArray::SafeDownCast(output->GetCellData()->GetArray("CellValues"));
        REQUIRE(output_ids != nullptr);
        REQUIRE(output_values != nullptr);
        REQUIRE(output_ids->GetNumberOfTuples() == count);
        REQUIRE(output_values->GetNumberOfTuples() == count);
        REQUIRE(output_values->GetNumberOfComponents() == 2);
        for (vtkIdType id = 0; id < count; ++id) {
            const auto original_id = expected[static_cast<std::size_t>(id)];
            CAPTURE(id, original_id);
            CHECK(output_ids->GetValue(id) == original_id);
            CHECK(output_values->GetComponent(id, 0) == 100.0 + static_cast<double>(original_id));
            CHECK(output_values->GetComponent(id, 1) == 0.25 + static_cast<double>(original_id));
            CHECK(output->GetCellType(id) == input->GetCellType(original_id));
        }
    };
    check_attributes(expected_ids);

    // 清空隐藏集后恢复所有分类，属性顺序与原始数据完全一致。
    hidden->Reset();
    hidden->Modified();
    filter->Modified();
    filter->Update();
    check_attributes({ 0, 1, 2, 3, 4, 5, 6, 7 });

    // 复用同一夹具，非法点 ID 必须使请求失败，且不能留下部分复制的输出。
    hidden->InsertNextValue(0);
    for (const vtkIdType invalid_id : { vtkIdType { -1 }, input->GetNumberOfPoints() }) {
        input->GetPolys()->ReplaceCellAtId(0, { 0, 2, invalid_id });
        input->Modified();
        filter->Modified();
        CHECK_FALSE(filter->Update(0, nullptr));
        CHECK(filter->GetOutput()->GetNumberOfCells() == 0);
        CHECK(filter->GetOutput()->GetNumberOfPoints() == 0);
    }
    input->GetPolys()->ReplaceCellAtId(0, { 0, 2, 4 });
    input->Modified();
    filter->Modified();
    REQUIRE(filter->Update(0, nullptr));
    check_attributes({ 1, 2, 3, 4, 5, 6, 7 });
}

TEST_CASE("MeshPipelineData preserves original typed IDs and published snapshots across hiding and clipping")
{
    MeshData mesh;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto original_snapshot = data.createSnapshot();
    REQUIRE(original_snapshot->visible_faces != nullptr);
    const auto original_ids = faceIdValues(original_snapshot->visible_faces);
    REQUIRE(original_ids.size() > 2);

    // 模型缓冲可以释放；GUI 源快照必须独立保活已发布坐标、拓扑和属性。
    mesh.clear();
    data.hideFaces({ 0, 2 });
    const auto hidden_snapshot = data.createSnapshot();
    auto expected_ids = original_ids;
    expected_ids.erase(std::remove(expected_ids.begin(), expected_ids.end(), 0), expected_ids.end());
    expected_ids.erase(std::remove(expected_ids.begin(), expected_ids.end(), 2), expected_ids.end());
    REQUIRE(faceIdValues(hidden_snapshot->visible_faces) == expected_ids);
    CHECK(faceIdValues(original_snapshot->visible_faces) == original_ids);

    // 将平面移到全部网格之外，确认新一次裁剪不会重写已发布的隐藏结果。
    vtkNew<vtkPlane> remove_all_plane;
    remove_all_plane->SetOrigin(-1.0e6, 0.0, 0.0);
    remove_all_plane->SetNormal(1.0, 0.0, 0.0);
    data.setClipPlane(remove_all_plane);
    const auto clipped_snapshot = data.createSnapshot();
    REQUIRE(clipped_snapshot->visible_faces->GetNumberOfCells() == 0);
    CHECK(faceIdValues(hidden_snapshot->visible_faces) == expected_ids);
    CHECK(faceIdValues(original_snapshot->visible_faces) == original_ids);

    data.setClipPlane(nullptr);
    data.showAllFaces();
    const auto restored_snapshot = data.createSnapshot();
    CHECK(faceIdValues(restored_snapshot->visible_faces) == original_ids);
    CHECK(faceIdValues(hidden_snapshot->visible_faces) == expected_ids);
    CHECK(clipped_snapshot->visible_faces->GetNumberOfCells() == 0);
}

TEST_CASE("MeshActor consumes completed mesh data through trivial producers")
{
    MeshData mesh;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    data.hideFaces({ 0, 2 });
    vtkNew<vtkPlane> keep_all_plane;
    keep_all_plane->SetOrigin(1.0e6, 0.0, 0.0);
    keep_all_plane->SetNormal(1.0, 0.0, 0.0);
    data.setClipPlane(keep_all_plane);
    const auto snapshot = data.createSnapshot();
    const auto published_ids = faceIdValues(snapshot->visible_faces);

    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(snapshot);
    MeshActorSelectOp select_op(actor);

    // 三类 mapper 均只接收数据；渲染更新不能沿连接触发 GUI 计算管线。
    for (vtkProp* prop : { &select_op.getFaceActor(), &select_op.getEdgeActor(), &select_op.getSolidActor() }) {
        auto* mesh_actor = vtkActor::SafeDownCast(prop);
        REQUIRE(mesh_actor != nullptr);
        auto* mapper = vtkPolyDataMapper::SafeDownCast(mesh_actor->GetMapper());
        REQUIRE(mapper != nullptr);
        auto* connection = mapper->GetInputConnection(0, 0);
        REQUIRE(connection != nullptr);
        CHECK(vtkTrivialProducer::SafeDownCast(connection->GetProducer()) != nullptr);
    }

    // 数据侧继续更新后，未安装新快照的 mapper 必须仍展示上一次发布的面集。
    data.hideFaces({ 1 });
    const auto newer_snapshot = data.createSnapshot();
    REQUIRE(faceIdValues(newer_snapshot->visible_faces) != published_ids);
    auto* face_actor = vtkActor::SafeDownCast(&select_op.getFaceActor());
    auto* face_mapper = vtkPolyDataMapper::SafeDownCast(face_actor->GetMapper());
    face_mapper->Update();
    CHECK(faceIdValues(face_mapper->GetInput()) == published_ids);
    actor->applyDataSnapshot(newer_snapshot);
    actor->applyDataSnapshot(snapshot); // 旧版本不能覆盖已经安装的新结果。
    face_mapper->Update();
    CHECK(faceIdValues(face_mapper->GetInput()) == faceIdValues(newer_snapshot->visible_faces));
}

TEST_CASE("Scalar bar titles wrap within two lines and elide the overflow", "[scalar-bar]")
{
    const std::pair<const char*, const char*> titles[] {
        { "f_long_imported_temperature_field_1", "long_imported\ntemperature_fie…" },
        { "f_temperature_data_on_solid_boundaries_1", "temperature_data\non_solid_bounda…" },
        { "f_long surface temperature imported solver result_1", "long surface\ntemperature imp…" },
        { "f_long-surface-temperature/imported.solver.result_1", "long-surface-\ntemperature/imp…" },
        { "f_long_temperature_1", "long_temperature" },
        { "f_longimportedtemperaturefield_1", "longimportedte\nmperaturefield" },
        { "f_long_abcdefghijklmnopqrstuvwx_1", "long_abcdefghi\njklmnopqrstuvwx" },
        { "f_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_1", "abcdefghijklmnop\nqrstuvwxyzABCDE…" },
        { "f_中文属性abcdefghijklmnopqrstuvwxyz_1", "中文属性abcdefghijk\nlmnopqrstuvwxyz" },
    };
    auto mesh = makeAttributeMesh();
    for (const auto& entry : titles)
        mesh.face_attributes_[entry.first] = mesh.face_attributes_.at("f_isolation_scalar_1");

    FaceHidingEnv env(std::move(mesh));
    AttributeOperator op(env.actor.get());
    vtkNew<vtkScalarBarActor> scalar_bar;
    AttriRenderStrategyScalar strategy(scalar_bar);
    for (const auto& [key, title] : titles) {
        CAPTURE(key);
        strategy.render(op, key, { });
        REQUIRE(scalar_bar->GetTitle());
        CHECK(std::string(scalar_bar->GetTitle()) == title);
    }
}

TEST_CASE("MeshActorManager preserves scalar bar across same-generation snapshots and clears it on reload")
{
    MeshData mesh = makeAttributeMesh();
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto initial_snapshot = data.createSnapshot();
    vtkNew<vtkRenderer> renderer;
    MeshActorManager manager;
    manager.bindRender(renderer);
    manager.loadMesh(7, initial_snapshot, renderer);
    manager.setAttriMode(7, "f_isolation_scalar_1", Mode::SCALAR,
        { { "scalar_range", std::vector<double> { 0.0, 1.0 } } });

    // 从渲染器查找实际颜色条，避免测试私有成员或仅验证属性调用成功。
    vtkScalarBarActor* scalar_bar = nullptr;
    auto* props = renderer->GetViewProps();
    props->InitTraversal();
    while (auto* prop = props->GetNextProp()) {
        if (auto* candidate = vtkScalarBarActor::SafeDownCast(prop)) {
            REQUIRE(scalar_bar == nullptr);
            scalar_bar = candidate;
        }
    }
    REQUIRE(scalar_bar != nullptr);
    REQUIRE(scalar_bar->GetVisibility());
    REQUIRE(scalar_bar->GetLookupTable() != nullptr);
    REQUIRE(std::string(scalar_bar->GetTitle()) == "isolation_scalar");
    auto* lookup_table = scalar_bar->GetLookupTable();
    AttributeOperator attribute_op(manager.getComponentActor(7).get());
    REQUIRE(attribute_op.getFaceMapper()->GetScalarVisibility());

    SECTION("manual face hiding") { data.hideFaces({ 0 }); }
    SECTION("clipping")
    {
        vtkNew<vtkPlane> plane;
        plane->SetOrigin(1.0e6, 0.0, 0.0);
        plane->SetNormal(1.0, 0.0, 0.0);
        data.setClipPlane(plane);
    }
    SECTION("overall visibility") { data.setVisibility(false); }

    // 同一份网格的显示更新必须保留属性模式、颜色条及其颜色映射。
    const auto updated_snapshot = data.createSnapshot();
    REQUIRE(updated_snapshot->generation == initial_snapshot->generation);
    manager.loadMesh(7, updated_snapshot, renderer);
    CHECK(scalar_bar->GetVisibility());
    CHECK(scalar_bar->GetLookupTable() == lookup_table);
    CHECK(std::string(scalar_bar->GetTitle()) == "isolation_scalar");
    CHECK(attribute_op.getFaceMapper()->GetScalarVisibility());

    // 重新加载会生成新的网格代次，旧属性模式及颜色条仍须按原契约清理。
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto reloaded_snapshot = data.createSnapshot();
    REQUIRE(reloaded_snapshot->generation != initial_snapshot->generation);
    manager.loadMesh(7, reloaded_snapshot, renderer);
    CHECK_FALSE(scalar_bar->GetVisibility());
    CHECK_FALSE(attribute_op.getFaceMapper()->GetScalarVisibility());

    // 新网格重新着色后，旧代次快照不能关闭颜色条或替换当前数据。
    manager.setAttriMode(7, "f_isolation_scalar_1", Mode::SCALAR, {});
    REQUIRE(scalar_bar->GetVisibility());
    manager.loadMesh(7, initial_snapshot, renderer);
    CHECK(scalar_bar->GetVisibility());
    CHECK(manager.getComponentActor(7)->dataGeneration() == reloaded_snapshot->generation);
}

TEST_CASE("Scalar restoration preserves another component's shared bar ownership and visibility", "[scalar-range]")
{
    auto mesh = makeAttributeMesh();
    MeshPipelineData pipeline;
    pipeline.loadModelData(MakeMeshDataVtk(mesh));
    const auto snapshot = pipeline.createSnapshot();
    vtkNew<vtkRenderer> renderer;
    MeshActorManager manager;
    manager.bindRender(renderer);
    manager.loadMesh(7, snapshot, renderer);
    manager.loadMesh(8, snapshot, renderer);
    manager.setAttriMode(7, "f_isolation_scalar_1", Mode::SCALAR,
        { { "scalar_range", std::vector<double> { 0.0, 1.0 } } });
    vtkScalarBarActor* scalar_bar = nullptr;
    auto* props = renderer->GetViewProps();
    props->InitTraversal();
    while (auto* prop = props->GetNextProp()) {
        if (auto* bar = vtkScalarBarActor::SafeDownCast(prop))
            scalar_bar = bar;
    }
    REQUIRE(scalar_bar);
    auto* lookup_table = scalar_bar->GetLookupTable();
    REQUIRE(scalar_bar->GetVisibility());
    auto restored = *snapshot;
    restored.scalar_config = ScalarDisplayConfig { "f_isolation_scalar_1", std::array { 10.0, 20.0 }, { } };
    manager.applyScalarConfig(8, restored, false);
    AttributeOperator other(manager.getComponentActor(8).get());
    CHECK(other.getFaceMapper()->GetScalarRange()[0] == 10.0);
    CHECK(other.getFaceMapper()->GetScalarRange()[1] == 20.0);
    CHECK(scalar_bar->GetLookupTable() == lookup_table);
    CHECK(scalar_bar->GetVisibility());
    // 无标量描述的快照不承担通用取消职责，已有着色应保持。
    manager.applyScalarConfig(8, *snapshot, false);
    CHECK(other.getFaceMapper()->GetScalarVisibility());
    CHECK(scalar_bar->GetVisibility());
    // 取消非归属组件不能关闭颜色条，取消归属组件后恢复也不能重新显示。
    manager.cancelAttri(8);
    CHECK(scalar_bar->GetVisibility());
    manager.cancelAttri(7);
    REQUIRE_FALSE(scalar_bar->GetVisibility());
    restored.scalar_config->mapping.reset();
    manager.applyScalarConfig(8, restored, false);
    CHECK_FALSE(scalar_bar->GetVisibility());
}

TEST_CASE("hideFaces ignores duplicate and invalid IDs and showAllFaces restores them")
{
    FaceHidingEnv env;

    vtkPolyData* output = env.faceOutput();
    const vtkIdType original_count = output->GetNumberOfCells();
    REQUIRE(original_count > 4);

    env.actor->hideFaces({ 0 });
    env.actor->hideFaces({ 0, 2, original_count + 100, -1 });
    output = env.faceOutput();
    REQUIRE(output->GetNumberOfCells() == original_count - 2);

    std::vector<vtkIdType> expected;
    for (vtkIdType id = 0; id < original_count; ++id) {
        if (id != 0 && id != 2)
            expected.push_back(id);
    }
    REQUIRE(faceIdValues(output) == expected);

    env.actor->showAllFaces();
    output = env.faceOutput();
    REQUIRE(output->GetNumberOfCells() == original_count);

    expected.clear();
    for (vtkIdType id = 0; id < original_count; ++id)
        expected.push_back(id);
    REQUIRE(faceIdValues(output) == expected);
}

TEST_CASE("showFaces restores requested faces while preserving other hidden faces")
{
    FaceHidingEnv env;
    const auto original_ids = faceIdValues(env.faceOutput());
    env.actor->hideFaces({ 0, 1, 2 });
    env.actor->showFaces({ 0, 0, -1, static_cast<vtkIdType>(original_ids.size()) });
    auto expected = original_ids;
    expected.erase(std::remove(expected.begin(), expected.end(), 1), expected.end());
    expected.erase(std::remove(expected.begin(), expected.end(), 2), expected.end());
    CHECK(faceIdValues(env.faceOutput()) == expected);
    env.actor->showFaces({ });
    CHECK(faceIdValues(env.faceOutput()) == expected);

    // 父组件隐藏时仅恢复指定面集合，其他渲染对象继续遵循当前组件开关与样式。
    env.actor->setVisibility(false);
    env.actor->showFaces({ -1 });
    CHECK_FALSE(env.actor->isVisible());
    env.actor->showFaces({ 2, -1, 1, 2, static_cast<vtkIdType>(original_ids.size()) });
    CHECK(env.actor->isVisible());
    CHECK(faceIdValues(env.faceOutput()) == std::vector<vtkIdType>({ 1, 2 }));
    MeshActorSelectOp op(env.actor);
    CHECK(op.getSolidActor().GetVisibility());
    CHECK(op.getEdgeActor().GetVisibility());
}

TEST_CASE("face isolation survives style changes and ends on restore or reload")
{
    FaceHidingEnv env;
    const auto original_ids = faceIdValues(env.faceOutput());
    MeshActorSelectOp op(env.actor);
    env.actor->isolateFaces({ 2, 0, 2, -1 });
    CHECK(faceIdValues(env.faceOutput()) == std::vector<vtkIdType>({ 0, 2 }));
    env.actor->setRenderStyle(MeshRenderStyle::Face);
    env.actor->setRenderStyle(MeshRenderStyle::FaceWithEdges);
    CHECK(op.getSolidActor().GetVisibility());
    CHECK(op.getEdgeActor().GetVisibility());
    env.actor->showFaces({ 1 });
    CHECK(faceIdValues(env.faceOutput()) == std::vector<vtkIdType>({ 0, 1, 2 }));
    CHECK(op.getSolidActor().GetVisibility());
    env.actor->showAllFaces();
    CHECK(faceIdValues(env.faceOutput()) == original_ids);
    CHECK(op.getSolidActor().GetVisibility());
    CHECK(op.getEdgeActor().GetVisibility());

    env.actor->isolateFaces({ 0 });
    MeshData reloaded_mesh;
    env.actor->loadModelData(MakeMeshDataVtk(reloaded_mesh));
    CHECK(faceIdValues(env.faceOutput()) == original_ids);
    CHECK(op.getSolidActor().GetVisibility());
}

//! @brief 面隔离后箭头随保留单元更新，原有属性策略仍可继续使用。
TEST_CASE("face isolation filters linked vectors and preserves scalar rendering")
{
    FaceHidingEnv env(makeAttributeMesh());
    AttributeOperator attribute_op(env.actor.get());
    MeshActorSelectOp select_op(env.actor);
    auto* glyph = attribute_op.getGlyph3DActor();
    std::string attribute;
    vtkIdType expected_arrows = 0;
    SECTION("vertex vectors")
    {
        attribute = "v_isolation_vector_3";
        // 隔离面 0、2 后，独立四边形的四点和三角形未被线引用的一点不再有箭头。
        expected_arrows = 18;
    }
    SECTION("edge vectors") { attribute = "e_isolation_vector_3"; expected_arrows = 23; }
    SECTION("face vectors") { attribute = "f_isolation_vector_3"; expected_arrows = 2; }
    SECTION("solid vectors") { attribute = "s_isolation_vector_3"; expected_arrows = 2; }

    // 先确认向量属性有效且生成了箭头，避免空输入使隔离断言假通过。
    env.actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    env.actor->renderAttribute(attribute, { });
    attribute_op.getGlyph3DMapper()->Update();
    REQUIRE(attribute_op.getGlyph3DMapper()->GetInput() != nullptr);
    REQUIRE(attribute_op.getGlyph3DMapper()->GetInput()->GetNumberOfCells() > 0);
    REQUIRE(glyph->GetVisibility());
    env.actor->isolateFaces({ 0, 2 });
    REQUIRE(glyph->GetVisibility());
    attribute_op.getGlyph3DMapper()->Update();
    auto* input_glyph = vtkGlyph3D::SafeDownCast(attribute_op.getGlyph3DMapper()->GetInputAlgorithm());
    REQUIRE(input_glyph);
    auto* input = vtkPolyData::SafeDownCast(input_glyph->GetInput());
    REQUIRE(input);
    CHECK(input->GetNumberOfPoints() == expected_arrows);

    // 换回相同属性时，保留的箭头、体和独立边仍可显示。
    env.actor->renderAttribute(attribute, { });
    CHECK(glyph->GetVisibility());
    CHECK(select_op.getSolidActor().GetVisibility());
    CHECK(select_op.getEdgeActor().GetVisibility());
    CHECK(faceIdValues(env.faceOutput()) == std::vector<vtkIdType>({ 0, 2 }));
    env.actor->setRenderStrategy(std::make_unique<AttriRenderStrategyScalar>());
    env.actor->renderAttribute("f_isolation_scalar_1", { });
    CHECK_FALSE(glyph->GetVisibility());
    CHECK(select_op.getSolidActor().GetVisibility());
    CHECK(faceIdValues(env.faceOutput()) == std::vector<vtkIdType>({ 0, 2 }));

    // 恢复完整面集合应保留当前标量模式，不需要再次应用属性策略。
    env.actor->showAllFaces();
    CHECK_FALSE(glyph->GetVisibility());
    CHECK(attribute_op.getFaceMapper()->GetScalarVisibility());
}

namespace {

//! @brief 生成规则三角面网格，覆盖原始 32 位连通性与隐藏后压缩连通性的切换。
MeshData makeTriangularSurface()
{
    MeshData mesh;
    constexpr Index side = 32;
    for (Index y = 0; y <= side; ++y) {
        for (Index x = 0; x <= side; ++x)
            mesh.vertex_positions_.push_back({ static_cast<double>(x), static_cast<double>(y), 0.0 });
    }
    mesh.vertex_count_ = static_cast<Index>(mesh.vertex_positions_.size());
    mesh.face_vertices_offset_.push_back(0);
    // 每个方格拆成两个三角面；面内部的黑色边线用于检查实际渲染结果。
    for (Index y = 0; y < side; ++y) {
        for (Index x = 0; x < side; ++x) {
            const Index a = y * (side + 1) + x;
            const Index b = a + 1;
            const Index c = a + side + 1;
            const Index d = c + 1;
            mesh.face_vertices_.insert(mesh.face_vertices_.end(), { a, b, d, a, d, c });
            mesh.face_vertices_offset_.push_back(static_cast<Index>(mesh.face_vertices_.size()) - 3);
            mesh.face_vertices_offset_.push_back(static_cast<Index>(mesh.face_vertices_.size()));
        }
    }
    return mesh;
}

//! @brief 读取刚完成的一帧，统计模型内部黑色线框像素，排除背景和外轮廓。
std::size_t countInteriorEdgePixels(vtkRenderWindow& window)
{
    window.Render();
    vtkNew<vtkWindowToImageFilter> capture;
    capture->SetInput(&window);
    capture->ReadFrontBufferOff();
    capture->ShouldRerenderOff();
    capture->Update();
    auto* image = capture->GetOutput();
    std::size_t count = 0;
    for (int y = 64; y < 256; ++y) {
        for (int x = 64; x < 256; ++x) {
            auto* pixel = static_cast<unsigned char*>(image->GetScalarPointer(x, y, 0));
            if (pixel[0] < 80 && pixel[1] < 80 && pixel[2] < 80)
                ++count;
        }
    }
    return count;
}

} // namespace

TEST_CASE("showAllFaces restores triangular surface wireframe after extensive hiding")
{
    FaceHidingEnv env(makeTriangularSurface());
    vtkNew<vtkRenderWindow> window;
    window->SetOffScreenRendering(1);
    window->SetMultiSamples(0);
    window->SetSize(320, 320);
    window->AddRenderer(env.renderer);
    env.actor->setRenderStyle(MeshRenderStyle::FaceWithEdges);
    MeshActorSelectOp select_op(env.actor);
    auto* face_actor = vtkActor::SafeDownCast(&select_op.getFaceActor());
    REQUIRE(face_actor != nullptr);
    face_actor->GetProperty()->SetColor(1.0, 1.0, 1.0);
    face_actor->GetProperty()->SetEdgeColor(0.0, 0.0, 0.0);
    face_actor->GetProperty()->LightingOff();
    env.renderer->SetBackground(0.7, 0.7, 0.7);
    auto* camera = env.renderer->GetActiveCamera();
    camera->SetPosition(16.0, 16.0, 100.0);
    camera->SetFocalPoint(16.0, 16.0, 0.0);
    camera->SetViewUp(0.0, 1.0, 0.0);
    camera->ParallelProjectionOn();
    camera->SetParallelScale(20.0);
    env.renderer->ResetCameraClippingRange();
    const auto original_edges = countInteriorEdgePixels(*window);
    REQUIRE(original_edges > 1000);
    const auto original_count = env.faceOutput()->GetNumberOfCells();

    // 连续隐藏中间约九成面、渲染压缩网格、再全部恢复，不能仅检查 EdgeVisibility 开关。
    std::vector<vtkIdType> hidden_ids;
    for (vtkIdType id = 64; id < original_count - 64; ++id)
        hidden_ids.push_back(id);
    for (int round = 0; round < 3; ++round) {
        env.actor->hideFaces(hidden_ids);
        REQUIRE(env.faceOutput()->GetNumberOfCells() == 128);
        countInteriorEdgePixels(*window);
        // 真实硬件拾取会切换选择着色器，随后一帧在压缩网格上恢复普通绘制着色器。
        vtkNew<vtkHardwareSelector> selector;
        selector->SetRenderer(env.renderer);
        selector->SetFieldAssociation(vtkDataObject::FIELD_ASSOCIATION_CELLS);
        selector->SetArea(0, 0, 319, 319);
        vtkSmartPointer<vtkSelection> selection;
        selection.TakeReference(selector->Select());
        REQUIRE(selection != nullptr);
        countInteriorEdgePixels(*window);
        env.actor->isolateFaces(hidden_ids);
        REQUIRE(env.faceOutput()->GetNumberOfCells() == original_count - 128);
        REQUIRE(countInteriorEdgePixels(*window) > 1000);
        env.actor->showAllFaces();
        REQUIRE(env.faceOutput()->GetNumberOfCells() == original_count);
        REQUIRE(face_actor->GetProperty()->GetEdgeVisibility() != 0);
        CAPTURE(round, original_edges);
        REQUIRE(countInteriorEdgePixels(*window) == original_edges);
    }
}

TEST_CASE("MeshPipelineData internal edges retain source point identities and attributes")
{
    MeshData mesh;
    mesh.init();
    // 0 号点未被体使用；共享面上的边必须去重，但不能压缩或重排原点编号。
    mesh.vertex_positions_ = { { 9, 9, 9 }, { 0, 0, 0 }, { 1, 0, 0 },
        { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    mesh.solid_types_ = { VTK_TETRA, VTK_TETRA };
    mesh.solid_vertices_ = { 1, 2, 3, 4, 1, 3, 2, 5 };
    mesh.solid_vertices_offset_ = { 0, 4, 8 };
    mesh.solid_faces_offset_ = { 0, 0, 0 };
    mesh.vertex_attributes_["v_tag"] = { 100, 101, 102, 103, 104, 105 };
    mesh.solid_attributes_["s_tag"] = { 10, 20 };

    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    const auto snapshot = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(snapshot->solid_internal_edges);
    auto* edges = snapshot->solid_internal_edges.GetPointer();
    REQUIRE(edges->GetNumberOfPoints() == 6);
    REQUIRE(edges->GetNumberOfCells() == 9);
    auto* point_ids = vtkIdTypeArray::SafeDownCast(edges->GetPointData()->GetArray("vtkOriginalPointIds"));
    auto* cell_ids = vtkIdTypeArray::SafeDownCast(edges->GetCellData()->GetArray("vtkOriginalCellIds"));
    auto* point_tags = edges->GetPointData()->GetArray("v_tag");
    auto* cell_tags = edges->GetCellData()->GetArray("s_tag");
    REQUIRE(point_ids);
    REQUIRE(cell_ids);
    REQUIRE(point_tags);
    REQUIRE(cell_tags);
    for (vtkIdType id = 0; id < 6; ++id) {
        double position[3];
        edges->GetPoint(id, position);
        CHECK(std::array<double, 3> { position[0], position[1], position[2] } == mesh.vertex_positions_[id]);
        CHECK(point_ids->GetValue(id) == id);
        CHECK(point_tags->GetComponent(id, 0) == 100 + id);
    }

    const std::set<std::pair<vtkIdType, vtkIdType>> expected {
        { 1, 2 }, { 1, 3 }, { 1, 4 }, { 2, 3 }, { 2, 4 }, { 3, 4 },
        { 1, 5 }, { 2, 5 }, { 3, 5 }
    };
    std::set<std::pair<vtkIdType, vtkIdType>> actual;
    for (vtkIdType id = 0; id < edges->GetNumberOfCells(); ++id) {
        vtkIdType count;
        const vtkIdType* ids;
        edges->GetLines()->GetCellAtId(id, count, ids);
        REQUIRE(count == 2);
        const auto [low, high] = std::minmax(ids[0], ids[1]);
        actual.emplace(low, high);
        // 共享边沿用最小源体单元的属性，其余边继承所属体单元。
        const vtkIdType source_id = high == 5 ? 1 : 0;
        CHECK(cell_ids->GetValue(id) == source_id);
        CHECK(cell_tags->GetComponent(id, 0) == (source_id == 0 ? 10 : 20));
    }
    CHECK(actual == expected);
    CHECK(snapshot->solid_surface->GetNumberOfCells() == 6);
    CHECK(snapshot->source->vertex_positions_ == mesh.vertex_positions_);
    CHECK(snapshot->source->solid_vertices_ == mesh.solid_vertices_);
}

TEST_CASE("MeshPipelineData reuses immutable internal edges until source reload")
{
    MeshData mesh;
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    // 普通表面和仅表面线框都不提内部边，首次切换只补线框。
    const auto surface = data.createSnapshot();
    CHECK_FALSE(surface->solid_internal_edges);
    CHECK_FALSE(data.createSnapshot(MeshRenderStyle::WireframeSurface)->solid_internal_edges);
    data.setVisibility(false);
    CHECK_FALSE(data.createSnapshot(MeshRenderStyle::WireframeInternal)->solid_internal_edges);
    data.setVisibility(true);
    const auto original = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(original->solid_internal_edges);
    CHECK_FALSE(original->mesh_outputs_rebuilt);
    CHECK(original->solid_surface == surface->solid_surface);
    CHECK_FALSE(surface->solid_internal_edges);
    auto* edges = original->solid_internal_edges.GetPointer();
    REQUIRE(edges->GetNumberOfCells() > 0);
    double first_point[3];
    edges->GetPoint(0, first_point);
    const auto original_edge_count = edges->GetNumberOfCells();

    // 裁剪掉全部体单元后，内部线框仍保持既有的完整原始体语义。
    MeshClipPlane plane;
    plane.enabled = true;
    plane.origin = { -1.0e6, 0.0, 0.0 };
    data.setClipPlane(plane);
    const auto clipped = data.createSnapshot();
    REQUIRE(clipped->solid_surface->GetNumberOfCells() == 0);
    CHECK(clipped->solid_internal_edges == edges);
    CHECK(edges->GetNumberOfCells() == original_edge_count);

    data.setClipPlane(plane);
    const auto repeated = data.createSnapshot();
    CHECK(repeated->solid_surface == clipped->solid_surface);
    data.hideFaces({ 0 });
    CHECK(data.createSnapshot()->solid_internal_edges == edges);
    data.setClipPlane(nullptr);
    CHECK(data.createSnapshot()->solid_internal_edges == edges);

    // 同一组件重新加载坐标后必须失效，旧快照仍能独立使用。
    for (auto& position : mesh.vertex_positions_)
        position[0] += 10.0;
    data.loadModelData(MakeMeshDataVtk(mesh));
    CHECK_FALSE(data.createSnapshot()->solid_internal_edges);
    const auto reloaded = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(reloaded->solid_internal_edges);
    CHECK(reloaded->solid_internal_edges != edges);
    double updated_point[3];
    reloaded->solid_internal_edges->GetPoint(0, updated_point);
    CHECK(updated_point[0] == first_point[0] + 10.0);
    double retained_point[3];
    edges->GetPoint(0, retained_point);
    CHECK(retained_point[0] == first_point[0]);
    CHECK(edges->GetNumberOfCells() == original_edge_count);

    // 两次发布之间隐藏再恢复同一体，旧线框已失效，仅切回内部线框模式时重新生成。
    REQUIRE(data.hideSolids({ 0 }));
    data.showAllSolids();
    CHECK_FALSE(data.createSnapshot()->solid_internal_edges);
    const auto regenerated = data.createSnapshot(MeshRenderStyle::WireframeInternal);
    REQUIRE(regenerated->solid_internal_edges);
    CHECK_FALSE(regenerated->mesh_outputs_rebuilt);
    CHECK(regenerated->solid_internal_edges != reloaded->solid_internal_edges);
    CHECK(regenerated->solid_internal_edges->GetNumberOfCells() == original_edge_count);
}

//! @brief 体箭头跟随可见体更新，保留已应用的比例与内部线框样式。
TEST_CASE("Solid vectors and isolated wireframe follow retained cells", "[visibility]")
{
    auto mesh = makeAttributeMesh();
    MeshPipelineData data;
    data.loadModelData(MakeMeshDataVtk(mesh));
    vtkNew<vtkRenderer> renderer;
    auto actor = std::make_shared<MeshActor>(renderer);
    actor->applyDataSnapshot(data.createSnapshot(MeshRenderStyle::WireframeInternal));
    MeshActorSelectOp select_op(actor);
    AttributeOperator attributes(actor.get());
    actor->setRenderStyle(MeshRenderStyle::WireframeInternal);
    actor->setRenderStrategy(std::make_unique<AttriRenderStrategyVector>());
    actor->renderAttribute("s_isolation_vector_3", { { "glyph_scale", 0.125 } });
    auto* connection = attributes.getGlyph3DMapper()->GetInputConnection(0, 0);
    REQUIRE(connection);
    auto* glyph = vtkGlyph3D::SafeDownCast(connection->GetProducer());
    REQUIRE(glyph);
    const auto glyph_input = [&] {
        auto* input = vtkPolyData::SafeDownCast(glyph->GetInput());
        REQUIRE(input);
        return input;
    };
    REQUIRE(glyph_input()->GetNumberOfPoints() == 2);
    double retained_center[3];
    glyph_input()->GetPoint(1, retained_center);

    data.hideSolids({ 0 });
    actor->applyDataSnapshot(data.createSnapshot(actor->getRenderStyle()));
    CHECK(glyph_input()->GetNumberOfPoints() == 1);
    CHECK(glyph->GetScaleFactor() == 0.125);
    for (int axis = 0; axis < 3; ++axis)
        CHECK(glyph_input()->GetPoint(0)[axis] == retained_center[axis]);

    data.isolateElements({}, { 1 });
    const auto isolated = data.createSnapshot(actor->getRenderStyle());
    actor->applyDataSnapshot(isolated);
    REQUIRE(isolated->solid_surface->GetNumberOfCells() > 0);
    CHECK(glyph_input()->GetNumberOfPoints() == 1);
    CHECK(attributes.getEdgeMapper()->GetInput()->GetNumberOfLines() == 0);
    CHECK(attributes.getSolidMapper()->GetInput()->GetNumberOfCells() == isolated->solid_surface->GetNumberOfCells());

    data.isolateElements({ 0 }, {});
    const auto faces_only = data.createSnapshot(actor->getRenderStyle());
    CHECK_FALSE(faces_only->solid_internal_edges);
    actor->applyDataSnapshot(faces_only);
    attributes.getGlyph3DMapper()->Update();
    CHECK(glyph_input()->GetNumberOfPoints() == 0);
    CHECK(attributes.getGlyph3DMapper()->GetInput()->GetNumberOfCells() == 0);

    data.restoreElements();
    const auto restored = data.createSnapshot(actor->getRenderStyle());
    REQUIRE(restored->solid_internal_edges);
    actor->applyDataSnapshot(restored);
    CHECK(glyph_input()->GetNumberOfPoints() == 2);
    CHECK(select_op.getEdgeActor().GetVisibility());
    CHECK(attributes.getSolidMapper()->GetInput()->GetNumberOfCells() == restored->solid_internal_edges->GetNumberOfCells());

    actor->setRenderStyle(MeshRenderStyle::Hidden);
    CHECK_FALSE(attributes.getGlyph3DActor()->GetVisibility());
    actor->setRenderStyle(MeshRenderStyle::WireframeInternal);
    CHECK(attributes.getGlyph3DActor()->GetVisibility());
}
