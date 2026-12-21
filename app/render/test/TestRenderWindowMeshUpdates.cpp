/**
 * @file TestRenderWindowMeshUpdates.cpp
 * @brief 不显示窗口地验证网格更新与属性渲染取消之间的边界，需要可用的 OpenGL 上下文。
 */
#include "ComponentData.h"
#include "MakeMeshData.h"
#include "MakeMeshDataVtk.h"
#include "MeshActorManager.h"
#include "ModelData.h"
#include "ModelLayer.h"
#include "QModelQuery.h"
#include "QRenderWindow.h"
#include "QRenderWindowStyle.h"
#include "QSelection.h"
#include "SessionQuery.h"
#include "renderStrategy/AttributeOperator.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QQuickRenderControl>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <catch2/catch_approx.hpp>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <utility>
#include <vector>
#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCellType.h>
#include <vtkCompositePolyDataMapper.h>
#include <vtkPartitionedDataSet.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkTexture.h>

namespace {
/** @brief 由渲染控制器同步真实 VTK 回调，整个过程不显示 Qt Quick 窗口。 */
struct MeshUpdateViewport {
    QQuickRenderControl control;
    QQuickWindow window { &control };
    QRenderWindow item;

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
#ifdef Q_OS_WIN
    // Windows 的 offscreen 插件不提供 OpenGL；渲染控制器使用原生上下文但不显示窗口。
    qputenv("QT_QPA_PLATFORM", "windows");
#else
    qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    QQuickVTKItem::setGraphicsApi();
    int argc = 1;
    char app_name[] = "TestRenderWindowMeshUpdates";
    char* argv[] = { app_name, nullptr };
    QGuiApplication app(argc, argv);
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

TEST_CASE("Viewport mesh type visibility preserves selection and updates highlighting", "[mesh-types][no-window]")
{
#ifdef Q_OS_WIN
    qputenv("QT_QPA_PLATFORM", "windows");
#else
    qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    QQuickVTKItem::setGraphicsApi();
    int argc = 1;
    char app_name[] = "TestRenderWindowMeshUpdates";
    char* argv[] = { app_name, nullptr };
    QGuiApplication app(argc, argv);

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

    SECTION("opening 1D from a hidden mesh keeps selections in both components") {
        constexpr Index other_id = 8;
        auto other_mesh = mesh.clone();
        for (auto& point : other_mesh->vertex_positions_)
            point[0] += 6.0;
        viewport.item.loadMeshData(other_id, MakeMeshDataVtk(*other_mesh));

        bool select_faces = false;
        SECTION("component selection") {}
        SECTION("face selection") { select_faces = true; }
        viewport.item.setSelectMode(select_faces ? "Face" : "Component");
        if (select_faces)
            pick(0.5, 0.5);
        pick(6.5, 0.5, select_faces);
        const auto before = select_faces ? std::vector<Index> { 0, 0 } : std::vector<Index> { other_id };
        REQUIRE(selectionIds() == before);

        viewport.item.setMeshVisibility(component_id, false);
        viewport.flush();
        QCoreApplication::processEvents();
        REQUIRE(selectionIds() == before);

        // 只打开 1D 时，重建目标组件的面输出也保留两组件的选择。
        setTypeVisible(1, -1, true);
        CHECK(selectionIds() == before);
        if (select_faces) {
            viewport.item.hideSelectedFaces();
            viewport.flush();
            const auto other = scene->mesh_actor_manager_->getComponentActor(other_id);
            REQUIRE(other);
            auto* mapper = AttributeOperator(other.get()).getFaceMapper();
            mapper->Update();
            CHECK(mapper->GetInput()->GetNumberOfCells() == 0);
        }
    }

    SECTION("selected faces survive 1D toggles") {
        viewport.item.setSelectMode("Face");
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { 0 });
        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == std::vector<Index> { 0 });
    }

    SECTION("component selection and its visible outline survive 1D toggles") {
        viewport.item.setSelectMode("Component");
        pick(0.5, 0.5);
        REQUIRE(selectionIds() == std::vector<Index> { component_id });
        auto* highlighted = findHighlight(2);
        REQUIRE(highlighted);
        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == std::vector<Index> { component_id });
        CHECK(highlighted->GetNumberOfCells() == 1);
        // 重新点选仍只能高亮三角面，关闭的 1D 不能重新进入高亮。
        viewport.item.clearSelection();
        pick(0.5, 0.5);
        CHECK(selectionIds() == std::vector<Index> { component_id });
        CHECK(highlighted->GetNumberOfCells() == 1);
        setTypeVisible(1, -1, true);
        CHECK(highlighted->GetNumberOfCells() == 2);
    }

    SECTION("closing 1D hides edge highlighting and keeps both edges selected") {
        const auto outline = query.findEdgeByEndpoints(component_id, 0, 1);
        const auto independent = query.findEdgeByEndpoints(component_id, 3, 4);
        REQUIRE(outline);
        REQUIRE(independent);
        viewport.item.setSelectMode("Edge");
        pick(0.75, 0.1);
        pick(3.0, 1.0, true);
        const auto ids = selectionIds();
        REQUIRE(ids.size() == 2);
        CHECK(std::ranges::find(ids, *outline) != ids.end());
        CHECK(std::ranges::find(ids, *independent) != ids.end());
        auto* highlighted = findHighlight(2);
        REQUIRE(highlighted);
        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == ids);
        CHECK(highlighted->GetNumberOfCells() == 1);
        setTypeVisible(1, -1, true);
        CHECK(selectionIds() == ids);
        CHECK(highlighted->GetNumberOfCells() == 2);
    }

    SECTION("face-only style keeps the independent edge selected when hiding triangles") {
        const auto outline = query.findEdgeByEndpoints(component_id, 0, 1);
        const auto independent = query.findEdgeByEndpoints(component_id, 3, 4);
        REQUIRE(outline);
        REQUIRE(independent);
        viewport.item.setSelectMode("Edge");
        pick(0.75, 0.1);
        pick(3.0, 1.0, true);
        REQUIRE(selectionIds() == std::vector<Index> { *outline, *independent });

        viewport.item.setMeshStyle(static_cast<int>(MeshRenderStyle::Face));
        viewport.flush();
        QCoreApplication::processEvents();
        REQUIRE(selectionIds() == std::vector<Index> { *outline, *independent });

        auto* highlighted = findHighlight(2);
        REQUIRE(highlighted);
        setTypeVisible(2, VTK_TRIANGLE, false);
        CHECK(selectionIds() == std::vector<Index> { *outline, *independent });
        CHECK(highlighted->GetNumberOfCells() == 1);
        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == std::vector<Index> { *outline, *independent });
        CHECK(highlighted->GetNumberOfCells() == 0);
    }

    SECTION("closing and opening 1D keep both edge selections after switching to the surface") {
        auto mixed = std::make_unique<MeshData>();
        mixed->init();
        mixed->vertex_positions_ = { { 0, 0, 0 }, { 2, 0, 0 }, { 1, 1, 0 }, { 3, 0, 0 }, { 3, 2, 0 },
            { 1, -1, 1 }, { 1, -1, -1 } };
        mixed->vertex_count_ = static_cast<Index>(mixed->vertex_positions_.size());
        mixed->edge_vertices_ = { 3, 4 };
        // 三个四面体围住 0、1 之间的边，提取体表面后不会绘制这条内部边。
        mixed->solid_types_ = { VTK_TETRA, VTK_TETRA, VTK_TETRA };
        mixed->solid_vertices_ = { 0, 1, 2, 5, 0, 1, 5, 6, 0, 1, 6, 2 };
        mixed->solid_vertices_offset_ = { 0, 4, 8, 12 };
        mixed->solid_faces_offset_ = { 0, 0, 0, 0 };
        auto component_operator = model.getComponentOperator(component_id);
        REQUIRE(component_operator);
        component_operator->replaceMesh(std::move(mixed));
        model.flushNotifications();
        viewport.item.onComponentChanged(component_id);

        // 体内边按全局端点 ID 回传，独立边按局部边 ID 回传。
        const auto p0 = query.pointGlobalId(component_id, 0);
        const auto p1 = query.pointGlobalId(component_id, 1);
        const auto independent = query.findEdgeByEndpoints(component_id, 3, 4);
        REQUIRE(p0 >= 0);
        REQUIRE(p1 >= 0);
        REQUIRE(independent);
        const std::vector<Index> both { p0, p1, *independent };
        viewport.item.setMeshStyle(static_cast<int>(MeshRenderStyle::WireframeInternal));
        viewport.item.setSelectMode("Edge");
        pick(0.75, 0.0);
        pick(3.0, 1.0, true);
        REQUIRE(std::ranges::is_permutation(selectionIds(), both));

        viewport.item.setMeshStyle(static_cast<int>(MeshRenderStyle::FaceWithEdges));
        viewport.flush();
        QCoreApplication::processEvents();
        REQUIRE(std::ranges::is_permutation(selectionIds(), both));

        setTypeVisible(1, -1, false);
        CHECK(std::ranges::is_permutation(selectionIds(), both));
        setTypeVisible(1, -1, true);
        CHECK(std::ranges::is_permutation(selectionIds(), both));
    }

    SECTION("only the current solid representation supports highlighting the retained edge") {
        auto mixed = mesh.clone();
        mixed->vertex_positions_.push_back({ 0, 0, 1 });
        mixed->solid_types_ = { VTK_TETRA };
        mixed->solid_vertices_ = { 0, 1, 2, 5 };
        mixed->solid_vertices_offset_ = { 0, 4 };
        mixed->solid_faces_offset_ = { 0, 0 };
        mixed->solid_attributes_["s_scalar_1"] = { 1.0 };
        viewport.item.loadMeshData(component_id, MakeMeshDataVtk(*mixed));
        REQUIRE(viewport.item.setAttriMode(component_id, "s_scalar_1", static_cast<int>(Mode::SCALAR),
            { { "display_range", QVariantList { 2.0, 2.0 } } }));

        const auto outline = query.findEdgeByEndpoints(component_id, 0, 1);
        REQUIRE(outline);
        viewport.item.setSelectMode("Edge");
        pick(0.75, 0.1);
        REQUIRE(selectionIds() == std::vector<Index> { *outline });
        auto* highlighted = findHighlight(1);
        REQUIRE(highlighted);

        SECTION("surface style excludes the solid filtered by the scalar range") {
            setTypeVisible(2, VTK_TRIANGLE, false);
            CHECK(selectionIds() == std::vector<Index> { *outline });
            CHECK(highlighted->GetNumberOfCells() == 0);
        }
        SECTION("internal wireframe still supports the shared edge") {
            viewport.item.setMeshStyle(static_cast<int>(MeshRenderStyle::WireframeInternal));
            setTypeVisible(2, VTK_TRIANGLE, false);
            CHECK(selectionIds() == std::vector<Index> { *outline });
            CHECK(highlighted->GetNumberOfCells() == 1);
        }
    }

    SECTION("hiding an independent line preserves its selected vertex and hides its highlight") {
        const auto face_point = query.pointGlobalId(component_id, 0);
        const auto line_point = query.pointGlobalId(component_id, 3);
        REQUIRE(face_point >= 0);
        REQUIRE(line_point >= 0);
        viewport.item.setSelectMode("Vertex");
        pick(0.0, 0.0);
        pick(3.0, 0.0, true);
        REQUIRE(selectionIds() == std::vector<Index> { face_point, line_point });
        auto* highlighted = findHighlight(2);
        REQUIRE(highlighted);

        setTypeVisible(1, -1, false);
        CHECK(selectionIds() == std::vector<Index> { face_point, line_point });
        CHECK(highlighted->GetNumberOfCells() == 1);
        setTypeVisible(1, -1, true);
        CHECK(selectionIds() == std::vector<Index> { face_point, line_point });
        CHECK(highlighted->GetNumberOfCells() == 2);
    }

    SECTION("hiding triangles keeps original face IDs and updates the highlights") {
        auto mixed = mesh.clone();
        mixed->vertex_positions_.insert(mixed->vertex_positions_.end(),
            { { 4, 0, 0 }, { 5, 0, 0 }, { 5, 1, 0 }, { 4, 1, 0 },
                { 6, 0, 0 }, { 7, 0, 0 }, { 6, 1, 0 } });
        mixed->face_vertices_.insert(mixed->face_vertices_.end(), { 5, 6, 7, 8, 9, 10, 11 });
        mixed->face_vertices_offset_.insert(mixed->face_vertices_offset_.end(), { 7, 10 });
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
        auto ids = selectionIds();
        std::ranges::sort(ids);
        REQUIRE(ids == std::vector<Index> { 0, 0, 1 });
        auto* highlighted = findHighlight(3);
        REQUIRE(highlighted);

        // 四边形的渲染下标改变，两个组件的原始面选择均保留。
        setTypeVisible(2, VTK_TRIANGLE, false);
        ids = selectionIds();
        std::ranges::sort(ids);
        CHECK(ids == std::vector<Index> { 0, 0, 1 });
        CHECK(highlighted->GetNumberOfCells() == 2);

        setTypeVisible(2, VTK_TRIANGLE, true);
        ids = selectionIds();
        std::ranges::sort(ids);
        CHECK(ids == std::vector<Index> { 0, 0, 1 });
        CHECK(highlighted->GetNumberOfCells() == 3);

        // 再次批量隐藏后，逐面恢复只恢复仍在选区中的三角面。
        setTypeVisible(2, VTK_TRIANGLE, false);
        viewport.item.showSelectedFaces();
        viewport.flush();
        QCoreApplication::processEvents();
        CHECK(selectionIds().empty());
        const auto actor = scene->mesh_actor_manager_->getComponentActor(component_id);
        const auto other_actor = scene->mesh_actor_manager_->getComponentActor(other_id);
        REQUIRE(actor);
        REQUIRE(other_actor);
        auto* kept_face = AttributeOperator(actor.get()).getFaceMapper();
        auto* other_faces = AttributeOperator(other_actor.get()).getFaceMapper();
        kept_face->Update();
        other_faces->Update();
        CHECK(kept_face->GetInput()->GetNumberOfCells() == 2);
        CHECK(other_faces->GetInput()->GetNumberOfCells() == 1);
    }

    SECTION("hiding a solid type preserves both selected volumes and only hides its highlight") {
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
        CHECK(selectionIds() == std::vector<Index> { 0, 1 });
        CHECK(highlighted->GetNumberOfCells() == 5);
        setTypeVisible(3, VTK_HEXAHEDRON, true);
        CHECK(selectionIds() == std::vector<Index> { 0, 1 });
        CHECK(highlighted->GetNumberOfCells() == 11);
    }

}
