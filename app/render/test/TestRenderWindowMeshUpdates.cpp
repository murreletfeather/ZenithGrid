/**
 * @file TestRenderWindowMeshUpdates.cpp
 * @brief 不显示窗口地验证网格更新与属性渲染取消之间的边界，需要可用的 OpenGL 上下文。
 */
#include "ComponentData.h"
#include "MakeMeshData.h"
#include "MakeMeshDataVtk.h"
#include "MeshActorManager.h"
#include "MeshActorSelectOp.h"
#include "QRenderWindow.h"
#include "QRenderWindowStyle.h"
#include "QSelection.h"
#include "ModelData.h"
#include "ModelLayer.h"
#include "QModelQuery.h"
#include "SessionQuery.h"
#include "renderStrategy/AttributeOperator.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QQuickRenderControl>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_approx.hpp>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <utility>
#include <vector>
#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCamera.h>
#include <vtkCellData.h>
#include <vtkCompositePolyDataMapper.h>
#include <vtkDisplaySizedImplicitPlaneRepresentation.h>
#include <vtkDisplaySizedImplicitPlaneWidget.h>
#include <vtkIdTypeArray.h>
#include <vtkPartitionedDataSet.h>
#include <vtkCellType.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkTexture.h>
#include <vtkUnstructuredGrid.h>

namespace {
/** @brief 启用真实 VTK 渲染队列，同时让测试窗口保持离屏。 */
void ensureTestApplication()
{
#ifdef Q_OS_WIN
    qputenv("QT_QPA_PLATFORM", "windows");
#else
    qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    QQuickVTKItem::setGraphicsApi();
    static int argc = 1;
    static char app_name[] = "TestRenderWindowMeshUpdates";
    static char* argv[] = { app_name, nullptr };
    static QGuiApplication app(argc, argv);
}

/** @brief 可注入迟到选择的视口，正常选择仍经真实拾取和渲染回传生成。 */
struct InspectableRenderWindow : QRenderWindow {
    using QRenderWindow::ElementSelection;
    using QRenderWindow::queueSelection;
};

/** @brief 由渲染控制器同步真实 VTK 回调，整个过程不显示 Qt Quick 窗口。 */
struct MeshUpdateViewport {
    QQuickRenderControl control;
    QQuickWindow window { &control };
    InspectableRenderWindow item;

    /** @brief 初始化离屏场景，避免使用 show() 驱动渲染队列。 */
    MeshUpdateViewport()
    {
        window.resize(320, 240);
        item.setParentItem(window.contentItem());
        item.setSize(QSizeF(320, 240));
        // 离屏测试仍需 OpenGL；无图形上下文的 CI 服务按环境条件跳过。
        if (!control.initialize())
            SKIP("No usable OpenGL scene graph; this viewport integration test requires OpenGL.");
    }

    /** @brief 在控件析构前释放场景图及其 VTK 资源。 */
    ~MeshUpdateViewport() { control.invalidate(); }

    /** @brief 消费已排队的网格安装及着色，并确认窗口始终不可见。 */
    void flush()
    {
        bool completed = false;
        item.dispatch_async([&completed](vtkRenderWindow*, QQuickVTKItem::vtkUserData) { completed = true; });
        control.polishItems();
        control.beginFrame();
        control.sync();
        control.endFrame();
        REQUIRE(completed);
        REQUIRE_FALSE(window.isVisible());
    }
};
}

TEST_CASE("Mesh reload preserves non-scalar rendering and explicit scalar cancellation still works", "[scalar-range][no-window]")
{
    ensureTestApplication();
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    const auto texture_path = directory.filePath("texture.png");
    {
        QImage image(2, 2, QImage::Format_RGB32);
        image.fill(Qt::white);
        QImageWriter texture_writer(texture_path, "PNG");
        const bool texture_saved = texture_writer.write(image);
        INFO(texture_path.toStdString());
        INFO(texture_writer.errorString().toStdString());
        REQUIRE(texture_saved);
    }

    auto mesh = MakeMeshDataWithAtri();
    MeshUpdateViewport viewport;
    viewport.item.loadMeshData(7, MakeMeshDataVtk(mesh));
    QRenderWindow::Data* scene = nullptr;
    viewport.item.dispatch_async([&scene](vtkRenderWindow*, QQuickVTKItem::vtkUserData user_data) {
        scene = QRenderWindow::Data::SafeDownCast(user_data);
    });
    viewport.flush();
    REQUIRE(scene);
    const auto actor = scene->mesh_actor_manager_->getComponentActor(7);
    REQUIRE(actor);
    AttributeOperator attributes(actor.get());

    // 普通网格重载不应额外执行通用取消：UV 贴图应保持绑定。
    REQUIRE(viewport.item.setAttriMode(7, "v_uv_2", static_cast<int>(Mode::UV), { { "texture_path", texture_path } }));
    viewport.flush();
    vtkSmartPointer<vtkTexture> texture = attributes.getFaceActor()->GetTexture();
    REQUIRE(texture);
    viewport.item.loadMeshData(7, MakeMeshDataVtk(mesh));
    viewport.flush();
    CHECK(attributes.getFaceActor()->GetTexture() == texture.GetPointer());

    // 新组件即使有同名向量，也不会继承本组件启用的箭头。
    REQUIRE(viewport.item.setAttriMode(7, "f_normal_3", static_cast<int>(Mode::VECTOR), { { "glyph_scale", 2.5 } }));
    viewport.flush();
    REQUIRE(attributes.getGlyph3DActor()->GetVisibility());
    viewport.item.loadMeshData(8, MakeMeshDataVtk(mesh));
    viewport.flush();
    const auto other_actor = scene->mesh_actor_manager_->getComponentActor(8);
    REQUIRE(other_actor);
    CHECK_FALSE(AttributeOperator(other_actor.get()).getGlyph3DActor()->GetVisibility());
    auto* glyph_mapper = attributes.getGlyph3DMapper();
    glyph_mapper->Update();
    const auto all_glyph_points = glyph_mapper->GetInput()->GetNumberOfPoints();
    REQUIRE(all_glyph_points > 0);
    // 重载前只画两个四边形的箭头，源网格换代后清除旧隐藏 ID。
    viewport.item.setMeshCellVisibility(7, 2, VTK_TRIANGLE, false);
    viewport.flush();
    glyph_mapper->Update();
    REQUIRE(glyph_mapper->GetInput()->GetNumberOfPoints() * 5 == all_glyph_points * 2);
    const double old_center_x = attributes.getFaceGlyphInput("f_normal_3")->GetBounds()[0];
    for (auto& point : mesh.vertex_positions_)
        point[0] += 10.0;
    mesh.face_attributes_.at("f_normal_3")[2] = 2.0;
    viewport.item.loadMeshData(7, MakeMeshDataVtk(mesh));
    viewport.flush();
    REQUIRE(attributes.getGlyph3DActor()->GetVisibility());
    glyph_mapper->Update();
    CHECK(glyph_mapper->GetInput()->GetNumberOfPoints() == all_glyph_points);
    CHECK(attributes.getFaceGlyphInput("f_normal_3")->GetBounds()[0] == Catch::Approx(old_center_x + 10.0));
    // 四边形 0 的新向量朝 +Z、长度为 2，沿用当前缩放 2.5 后高度应为 5。
    CHECK(glyph_mapper->GetInput()->GetBounds()[5] == Catch::Approx(5.0));
    viewport.item.setMeshCellVisibility(7, 2, -1, false);
    viewport.flush();
    glyph_mapper->Update();
    CHECK(glyph_mapper->GetInput()->GetNumberOfPoints() == 0);
    viewport.item.setMeshCellVisibility(7, 2, -1, true);
    viewport.flush();
    glyph_mapper->Update();
    CHECK(glyph_mapper->GetInput()->GetNumberOfPoints() == all_glyph_points);
    viewport.item.cancelComponentAttri(7);
    viewport.flush();
    CHECK_FALSE(attributes.getGlyph3DActor()->GetVisibility());

    // 无筛选时取消标量也必须关闭着色，不能只删除快照中的配置。
    REQUIRE(viewport.item.setAttriMode(7, "f_scalar_1", static_cast<int>(Mode::SCALAR), { }));
    viewport.flush();
    REQUIRE(attributes.getFaceMapper()->GetScalarVisibility());
    viewport.item.cancelComponentAttri(7);
    viewport.flush();
    CHECK_FALSE(attributes.getFaceMapper()->GetScalarVisibility());
}

//! @brief 对象树关闭网格后，真实框选回传只带仍可见组件的选中项。
TEST_CASE("Closing a mesh preserves selection on other meshes", "[visibility][no-window]")
{
    ensureTestApplication();
    const bool faces = GENERATE(true, false);
    const bool preselect_b = GENERATE(false, true);
    CAPTURE(faces, preselect_b);
    constexpr Index a = 7;
    constexpr Index b = 8;
    auto mesh_a = MakeMeshData();
    auto mesh_b = MakeMeshData();
    for (auto& point : mesh_b.vertex_positions_)
        point[0] += 6.0;
    MeshUpdateViewport viewport;
    auto& item = viewport.item;
    item.loadMeshData(a, MakeMeshDataVtk(mesh_a));
    item.loadMeshData(b, MakeMeshDataVtk(mesh_b));
    item.setPenetrating(true);
    item.setSelectMode(faces ? "Face" : "Solid");

    QRenderWindow::Data* scene = nullptr;
    item.dispatch_async([&](vtkRenderWindow* window, QQuickVTKItem::vtkUserData data) {
        scene = QRenderWindow::Data::SafeDownCast(data);
        window->SetSize(320, 240);
        auto* camera = scene->renderer_->GetActiveCamera();
        camera->SetPosition(5.0, 0.5, 20.0);
        camera->SetFocalPoint(5.0, 0.5, 0.0);
        camera->ParallelProjectionOn();
        camera->SetParallelScale(5.0);
        scene->renderer_->ResetCameraClippingRange();
    });
    viewport.flush();
    REQUIRE(scene);

    // 通过交互样式在两个不重叠的网格上框选。鼠标事件会触发真实选择回传。
    const auto box = [&](double x) {
        item.dispatch_async([&, x](vtkRenderWindow* window, QQuickVTKItem::vtkUserData) {
            auto* interactor = window->GetInteractor();
            scene->renderer_->SetWorldPoint(x, 0.5, 0.5, 1.0);
            scene->renderer_->WorldToDisplay();
            const auto* pixel = scene->renderer_->GetDisplayPoint();
            const int px = static_cast<int>(pixel[0]), py = static_cast<int>(pixel[1]);
            interactor->SetControlKey(1);
            interactor->SetEventPosition(px - 4, py - 4);
            scene->style_->OnLeftButtonDown();
            interactor->SetEventPosition(px + 4, py + 4);
            scene->style_->OnMouseMove();
            scene->style_->OnLeftButtonUp();
            interactor->SetControlKey(0);
        });
        viewport.flush();
        QCoreApplication::processEvents();
    };
    const auto expect_selection = [&](std::size_t count, Index component) {
        std::unique_ptr<QSelection> selection(item.selectedIDs());
        REQUIRE(selection);
        CHECK(selection->size() == count);
        if (count)
            CHECK(selection->getComponentId() == component);
    };
    const auto highlight_count = [&] {
        int count = 0;
        item.dispatch_async([&](vtkRenderWindow*, QQuickVTKItem::vtkUserData) {
            auto* actors = scene->renderer_->GetActors();
            actors->InitTraversal();
            while (auto* actor = actors->GetNextActor()) {
                auto* mapper = vtkCompositePolyDataMapper::SafeDownCast(actor->GetMapper());
                auto* partitions = mapper ? vtkPartitionedDataSet::SafeDownCast(mapper->GetInputDataObject(0, 0)) : nullptr;
                if (!partitions)
                    continue;
                for (unsigned int i = 0; i < partitions->GetNumberOfPartitions(); ++i) {
                    if (auto* poly = vtkPolyData::SafeDownCast(partitions->GetPartition(i)); poly && poly->GetNumberOfCells() > 0)
                        ++count;
                }
            }
        });
        viewport.flush();
        return count;
    };

    box(0.5);
    expect_selection(1, a);
    const auto actor_a = scene->mesh_actor_manager_->getComponentActor(a);
    const auto actor_b = scene->mesh_actor_manager_->getComponentActor(b);
    REQUIRE(actor_a);
    REQUIRE(actor_b);
    const InspectableRenderWindow::ElementSelection old_a { { 0 }, actor_a->dataGeneration() };
    if (preselect_b)
        box(6.5);
    CHECK(highlight_count() == (preselect_b ? 2 : 1));

    item.setMeshVisibility(a, false);
    viewport.flush();
    QCoreApplication::processEvents();
    expect_selection(preselect_b ? 1 : 0, b);
    CHECK(highlight_count() == (preselect_b ? 1 : 0));

    // 同代次的 A 仍因已关闭被拒绝，后续 B 的真实回传可以继续使用。
    auto stale = std::make_shared<Selection>();
    stale->type = faces ? ElementEnum::Face : ElementEnum::Solid;
    stale->component_id = a;
    stale->ids = { 0 };
    if (faces)
        item.queueSelection(stale, { { a, old_a } }, {}, item.selectionRevision());
    else
        item.queueSelection(stale, {}, { { a, old_a } }, item.selectionRevision());
    QCoreApplication::processEvents();
    expect_selection(preselect_b ? 1 : 0, b);

    if (!preselect_b)
        box(6.5);
    expect_selection(1, b);
    CHECK(highlight_count() == 1);

    // 显示 A 本身也不能恢复旧高亮，不能靠后续显隐命令的全局清选通过。
    item.setMeshVisibility(a, true);
    viewport.flush();
    REQUIRE(actor_a->isVisibilityEnabled());
    expect_selection(1, b);
    CHECK(highlight_count() == 1);
    item.setMeshVisibility(a, false);
    viewport.flush();

    QVariantList updates;
    const auto connection = QObject::connect(&item, &QRenderWindow::meshCellVisibilityChanged, &item,
        [&](Index id, const QVariantList& counts) {
            if (id == b)
                updates = counts;
        });
    int component_updates = 0;
    const auto overall = QObject::connect(&item, &QRenderWindow::componentVisibilityChanged, &item,
        [&](Index id) {
            if (id == b)
                ++component_updates;
        });
    AttributeOperator attributes(actor_b.get());
    if (preselect_b) {
        const auto cell_count = [&] {
            auto* mapper = faces ? attributes.getFaceMapper() : attributes.getSolidMapper();
            mapper->Update();
            return mapper->GetInput()->GetNumberOfCells();
        };
        const auto before = cell_count();
        if (faces)
            item.hideSelectedFaces();
        else
            item.hideSelectedSolids();
        viewport.flush();
        CHECK(cell_count() < before);
    } else {
        if (faces)
            item.isolateSelectedFaces();
        else
            item.isolateSelectedSolids();
        viewport.flush();
        REQUIRE(actor_b->isVisibilityEnabled());
        CHECK_FALSE(actor_a->isVisibilityEnabled());
        auto* mapper = faces ? attributes.getSolidMapper() : attributes.getFaceMapper();
        mapper->Update();
        CHECK(mapper->GetInput()->GetNumberOfCells() == 0);
    }

    // 手动隐藏只更新所选维度，隔离则同时更新边、面和体。
    QObject::disconnect(connection);
    QObject::disconnect(overall);
    CHECK(component_updates == (preselect_b ? 0 : 1));
    REQUIRE(updates.size() == 3);
    CHECK(updates[0].isValid() == !preselect_b);
    CHECK(updates[1].isValid() == (!preselect_b || faces));
    CHECK(updates[2].isValid() == (!preselect_b || !faces));
    CHECK(highlight_count() == 0);
}

//! @brief 通过实际视口入口验证关闭的网格在隔离时跳过裁剪，重新显示后补算。
TEST_CASE("Isolating a mesh leaves hidden meshes pending until shown", "[visibility][no-window]")
{
    ensureTestApplication();
    constexpr Index a = 7;
    constexpr Index b = 8;
    auto mesh_a = MakeMeshData();
    auto mesh_b = MakeMeshData();
    for (auto& point : mesh_b.vertex_positions_)
        point[0] += 6.0;
    MeshUpdateViewport viewport;
    auto& item = viewport.item;
    item.loadMeshData(a, MakeMeshDataVtk(mesh_a));
    item.loadMeshData(b, MakeMeshDataVtk(mesh_b));
    item.setMeshVisibility(a, false);

    QRenderWindow::Data* scene = nullptr;
    item.dispatch_async([&](vtkRenderWindow*, QQuickVTKItem::vtkUserData data) {
        scene = QRenderWindow::Data::SafeDownCast(data);
    });
    viewport.flush();
    REQUIRE(scene);
    const auto actor_a = scene->mesh_actor_manager_->getComponentActor(a);
    const auto actor_b = scene->mesh_actor_manager_->getComponentActor(b);
    REQUIRE(actor_a);
    REQUIRE(actor_b);
    CHECK_FALSE(actor_a->isVisibilityEnabled());
    const MeshActorSelectOp select_a(actor_a);
    const MeshActorSelectOp select_b(actor_b);
    const vtkSmartPointer<vtkUnstructuredGrid> before_clip = select_a.getClippedSolidData();
    REQUIRE(before_clip);
    REQUIRE(before_clip->GetNumberOfCells() == 2);

    // 保留 x >= 2 的体。渲染控件回传平面后，GUI 只为可见的 B 发布裁剪结果。
    item.setMeshClip(true);
    item.dispatch_async([&](vtkRenderWindow*, QQuickVTKItem::vtkUserData) {
        auto* plane = scene->plane_widget_->GetDisplaySizedImplicitPlaneRepresentation();
        plane->SetOrigin(2.0, 0.0, 0.0);
        plane->SetNormal(-1.0, 0.0, 0.0);
        scene->plane_widget_->InvokeEvent(vtkCommand::InteractionEvent);
    });
    viewport.flush();
    QCoreApplication::processEvents();
    viewport.flush();
    QCoreApplication::processEvents();

    auto selected = std::make_shared<Selection>();
    selected->type = ElementEnum::Solid;
    selected->component_id = b;
    selected->ids = { 0 };
    item.queueSelection(selected, {}, { { b, { { 0 }, actor_b->dataGeneration() } } }, item.selectionRevision());
    QCoreApplication::processEvents();
    item.setMeshVisibility(a, false);
    item.isolateSelectedSolids();
    viewport.flush();
    CHECK_FALSE(actor_a->isVisibilityEnabled());
    CHECK(select_a.getClippedSolidData() == before_clip.GetPointer());
    CHECK(actor_b->isVisibilityEnabled());
    CHECK(select_b.getClippedSolidData()->GetNumberOfCells() == 1);

    item.setMeshVisibility(a, true);
    viewport.flush();
    CHECK(actor_a->isVisibilityEnabled());
    auto* clipped = select_a.getClippedSolidData();
    REQUIRE(clipped);
    CHECK(clipped != before_clip.GetPointer());
    REQUIRE(clipped->GetNumberOfCells() == 1);
    auto* ids = vtkIdTypeArray::SafeDownCast(clipped->GetCellData()->GetArray("vtkOriginalCellIds"));
    REQUIRE(ids);
    CHECK(ids->GetValue(0) == 1);
}

TEST_CASE("Viewport mesh type visibility clears selection when outputs are rebuilt", "[mesh-types][no-window]")
{
    ensureTestApplication();

    ModelLayer model;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    auto& mesh = *component->mesh;
    mesh.init();
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 2, 0, 0 }, { 0, 2, 0 }, { 3, 0, 0 }, { 3, 2, 0 } };
    mesh.face_vertices_ = { 0, 1, 2 };
    mesh.face_vertices_offset_ = { 0, 3 };
    mesh.edge_vertices_ = { 3, 4 };
    ComponentDatas components;
    components.push_back(std::move(component));
    const auto model_id = model.addModel("1D visibility", std::move(components));
    const auto component_id = model.modelById(model_id)->componentIds().front();
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    MeshUpdateViewport viewport;
    viewport.item.setModelQuery(&model_query);
    viewport.item.onComponentChanged(component_id);

    // 通过视口的实际拾取入口选择面、组件或指定的边。
    QRenderWindow::Data* scene = nullptr;
    const auto pick = [&](double x, double y, bool append = false) {
        viewport.item.dispatch_async([&](vtkRenderWindow* window, QQuickVTKItem::vtkUserData user_data) {
            scene = QRenderWindow::Data::SafeDownCast(user_data);
            REQUIRE(scene);
            auto* renderer = scene->renderer_.GetPointer();
            renderer->ResetCamera();
            renderer->SetWorldPoint(x, y, 0.0, 1.0);
            renderer->WorldToDisplay();
            const auto* point = renderer->GetDisplayPoint();
            auto* interactor = window->GetInteractor();
            interactor->SetEventPosition(static_cast<int>(point[0]), static_cast<int>(point[1]));
            interactor->SetControlKey(append);
            scene->style_->SetClick();
            scene->style_->OnLeftButtonUp();
            interactor->SetControlKey(false);
        });
        viewport.flush();
        QCoreApplication::processEvents();
    };

    const auto selectionIds = [&] {
        const std::unique_ptr<QSelection> selection(viewport.item.selectedIDs());
        REQUIRE(selection);
        return selection->get()->ids;
    };
    const auto setTypeVisible = [&](int dimension, int type, bool visible) {
        viewport.item.setMeshCellVisibility(component_id, dimension, type, visible);
        viewport.flush();
        QCoreApplication::processEvents();
    };

    const auto findHighlight = [&](vtkIdType cell_count) -> vtkPartitionedDataSet* {
        REQUIRE(scene);
        auto* props = scene->renderer_->GetActors();
        props->InitTraversal();
        while (auto* prop = props->GetNextActor()) {
            if (!prop->GetVisibility() || prop->GetPickable())
                continue;
            if (auto* mapper = vtkCompositePolyDataMapper::SafeDownCast(prop->GetMapper())) {
                auto* data = vtkPartitionedDataSet::SafeDownCast(mapper->GetInputDataObject(0, 0));
                if (data && data->GetNumberOfCells() == cell_count)
                    return data;
            }
        }
        return nullptr;
    };

    SECTION("opening only 1D from a closed mesh clears the other selection") {
        constexpr Index other_id = 8;
        auto other_mesh = mesh.clone();
        for (auto& point : other_mesh->vertex_positions_)
            point[0] += 6.0;
        viewport.item.loadMeshData(other_id, MakeMeshDataVtk(*other_mesh));

        viewport.item.setSelectMode("Face");
        pick(0.5, 0.5);
        pick(6.5, 0.5, true);
        REQUIRE(selectionIds() == std::vector<Index> { 0, 0 });

        viewport.item.setMeshVisibility(component_id, false);
        viewport.flush();
        QCoreApplication::processEvents();
        REQUIRE(selectionIds() == std::vector<Index> { 0 });

        setTypeVisible(1, -1, true);
        CHECK(selectionIds().empty());
        const auto actor = scene->mesh_actor_manager_->getComponentActor(component_id);
        REQUIRE(actor);
        AttributeOperator attributes(actor.get());
        attributes.getEdgeMapper()->Update();
        attributes.getFaceMapper()->Update();
        CHECK(attributes.getEdgeMapper()->GetInput()->GetNumberOfCells() == 1);
        CHECK(attributes.getFaceMapper()->GetInput()->GetNumberOfCells() == 0);
    }

    SECTION("restoring selected faces on a closed mesh reports all dimensions")
    {
        viewport.item.setSelectMode("Face");
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { 0 });

        // 整体关闭后，渲染队列尚未清理选区时仍能执行显示选中面。
        viewport.item.setMeshVisibility(component_id, false);
        QVariantList updates;
        const auto connection = QObject::connect(&viewport.item, &QRenderWindow::meshCellVisibilityChanged, &viewport.item,
            [&](Index, const QVariantList& counts) { updates = counts; });
        viewport.item.showSelectedFaces();
        QObject::disconnect(connection);
        REQUIRE(updates.size() == 3);
        for (const auto& counts : updates)
            CHECK(counts.isValid());
    }

    SECTION("closing 1D clears component selection and a repeated request keeps a new selection") {
        viewport.item.setSelectMode("Component");
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { component_id });
        REQUIRE(findHighlight(2));

        setTypeVisible(1, -1, false);
        CHECK(selectionIds().empty());
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { component_id });
        CHECK(findHighlight(1));

        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == std::vector<Index> { component_id });
        CHECK(findHighlight(1));

        setTypeVisible(1, -1, true);
        CHECK(selectionIds().empty());
        pick(0.5, 0.5);
        CHECK(findHighlight(2));
    }

    SECTION("isolated independent edges can only be picked after reopening 1D")
    {
        viewport.item.setSelectMode("Face");
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { 0 });
        viewport.item.isolateSelectedFaces();
        viewport.flush();
        QCoreApplication::processEvents();

        // 独立边不在隔离结果内，即使样式允许画线也不能命中。
        viewport.item.setSelectMode("Edge");
        pick(3.0, 1.0);
        CHECK(selectionIds().empty());
        setTypeVisible(1, -1, true);
        pick(3.0, 1.0);
        CHECK(selectionIds().size() == 1);
    }

    SECTION("closing 1D clears point or edge selection") {
        bool points = false;
        SECTION("point selection") { points = true; }
        SECTION("edge selection") {}
        viewport.item.setSelectMode(points ? "Vertex" : "Edge");
        pick(points ? 0.0 : 0.75, points ? 0.0 : 0.1);
        pick(3.0, points ? 0.0 : 1.0, true);
        REQUIRE(selectionIds().size() == 2);
        auto* highlighted = findHighlight(2);
        REQUIRE(highlighted);

        setTypeVisible(1, -1, false);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
        setTypeVisible(1, -1, true);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
    }

    SECTION("face type changes clear selections across components and permit picking original IDs again") {
        auto mixed = mesh.clone();
        mixed->vertex_positions_.insert(mixed->vertex_positions_.end(),
            { { 4, 0, 0 }, { 5, 0, 0 }, { 5, 1, 0 }, { 4, 1, 0 } });
        mixed->face_vertices_.insert(mixed->face_vertices_.end(), { 5, 6, 7, 8 });
        mixed->face_vertices_offset_.push_back(7);
        viewport.item.loadMeshData(component_id, MakeMeshDataVtk(*mixed));

        constexpr Index other_id = 8;
        auto other = mesh.clone();
        for (auto& point : other->vertex_positions_)
            point[0] += 8.0;
        viewport.item.loadMeshData(other_id, MakeMeshDataVtk(*other));
        viewport.item.setSelectMode("Face");
        pick(0.5, 0.5);
        pick(4.5, 0.5, true);
        pick(8.5, 0.5, true);
        REQUIRE(selectionIds().size() == 3);
        auto* highlighted = findHighlight(3);
        REQUIRE(highlighted);

        // 隐藏三角形后四边形的渲染下标前移，重选仍须返回原始面 ID。
        setTypeVisible(2, VTK_TRIANGLE, false);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
        pick(4.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { 1 });

        setTypeVisible(2, VTK_TRIANGLE, true);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
        pick(0.5, 0.5);
        CHECK(selectionIds() == std::vector<Index> { 0 });
    }

    SECTION("solid type changes clear selection before remapping the visible solid") {
        auto solids = MakeMeshData();
        solids.face_vertices_.clear();
        solids.face_vertices_offset_ = { 0 };
        solids.edge_vertices_.clear();
        viewport.item.loadMeshData(component_id, MakeMeshDataVtk(solids));
        viewport.item.setSelectMode("Solid");
        pick(0.5, 0.5);
        pick(3.5, 0.25, true);
        REQUIRE(selectionIds() == std::vector<Index> { 0, 1 });
        auto* highlighted = findHighlight(11); // 六面体 6 面，楔体 5 面。
        REQUIRE(highlighted);

        setTypeVisible(3, VTK_HEXAHEDRON, false);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
        pick(3.5, 0.25);
        REQUIRE(selectionIds() == std::vector<Index> { 1 });

        // 通过真实窗口切换样式，首次补线框应保留楔体选择，再次进入复用同一输出。
        const auto actor = scene->mesh_actor_manager_->getComponentActor(component_id);
        REQUIRE(actor);
        auto* mapper = AttributeOperator(actor.get()).getSolidMapper();
        const auto switch_style = [&](MeshRenderStyle style) {
            viewport.item.setMeshStyle(static_cast<int>(style));
            viewport.flush();
            QCoreApplication::processEvents();
            mapper->Update();
        };
        switch_style(MeshRenderStyle::WireframeInternal);
        const vtkSmartPointer<vtkPolyData> wedge = mapper->GetInput();
        REQUIRE(wedge);
        CHECK(wedge->GetNumberOfLines() == 9);
        CHECK(selectionIds() == std::vector<Index> { 1 });
        switch_style(MeshRenderStyle::FaceWithEdges);
        CHECK(mapper->GetInput()->GetNumberOfPolys() == 5);
        switch_style(MeshRenderStyle::WireframeInternal);
        CHECK(mapper->GetInput() == wedge.GetPointer());

        setTypeVisible(3, VTK_HEXAHEDRON, true);
        CHECK(selectionIds().empty());
        CHECK(highlighted->GetNumberOfCells() == 0);
        mapper->Update();
        CHECK(mapper->GetInput()->GetNumberOfLines() == 21);
        CHECK(wedge->GetNumberOfLines() == 9);
    }
}
