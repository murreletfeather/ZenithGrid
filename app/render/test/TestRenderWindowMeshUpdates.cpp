/**
 * @file TestRenderWindowMeshUpdates.cpp
 * @brief 不显示窗口地验证网格更新与属性渲染取消之间的边界，需要可用的 OpenGL 上下文。
 */
#include "MakeMeshData.h"
#include "MakeMeshDataVtk.h"
#include "MeshActorManager.h"
#include "QRenderWindow.h"
#include "renderStrategy/AttributeOperator.h"

#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QQuickRenderControl>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <vtkActor.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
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
    // 三个三角形先隐藏。重载前后的第一份箭头输出都只含两个四边形。
    viewport.item.setMeshCellVisibility(7, 2, VTK_TRIANGLE, false);
    viewport.flush();
    glyph_mapper->Update();
    REQUIRE(glyph_mapper->GetInput()->GetNumberOfPoints() * 5 == all_glyph_points * 2);
    const double old_min_x = glyph_mapper->GetInput()->GetBounds()[0];
    for (auto& point : mesh.vertex_positions_)
        point[0] += 10.0;
    mesh.face_attributes_.at("f_normal_3")[2] = 2.0;
    viewport.item.loadMeshData(7, MakeMeshDataVtk(mesh));
    viewport.flush();
    REQUIRE(attributes.getGlyph3DActor()->GetVisibility());
    glyph_mapper->Update();
    CHECK(glyph_mapper->GetInput()->GetNumberOfPoints() * 5 == all_glyph_points * 2);
    CHECK(glyph_mapper->GetInput()->GetBounds()[0] == Catch::Approx(old_min_x + 10.0));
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
