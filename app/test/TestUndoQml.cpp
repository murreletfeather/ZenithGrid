/** @file TestUndoQml.cpp
 * @brief 实际 QML 删除与选择器失效路径回归测试
 */
#include "ComponentData.h"
#include "ComponentOperator.h"
#include "FeatureContext.h"
#include "FeatureHandler.h"
#include "FeatureRegistrar.h"
#include "FeatureSystem.h"
#include "GeometryBuilder.h"
#include "GeometryData.h"
#include "MeshData.h"
#include "ModelLayer.h"
#include "QFeatureInfo.h"
#include "QModelManager.h"
#include "QModelQuery.h"
#include "QRenderWindow.h"
#include "QSelection.h"
#include "SessionQuery.h"
#include "TreeModel.h"
#include "TreeModelTestHelpers.h"
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QPersistentModelIndex>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickVTKItem.h>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <utility>

Q_IMPORT_QML_PLUGIN(app_corePlugin)
Q_IMPORT_QML_PLUGIN(app_modelPlugin)
Q_IMPORT_QML_PLUGIN(app_renderPlugin)
Q_IMPORT_QML_PLUGIN(app_model_systemsPlugin)
Q_IMPORT_QML_PLUGIN(app_model_systems_algoPlugin)
Q_IMPORT_QML_PLUGIN(app_model_systems_ioPlugin)
Q_IMPORT_QML_PLUGIN(app_model_systems_editPlugin)
Q_IMPORT_QML_PLUGIN(app_model_systems_featurePlugin)

namespace {
class ManySelectors : public systems::feature::FeatureHandler {
public:
    void setup(systems::feature::FeatureRegistrar& reg, systems::feature::FeatureContext&) override
    {
        for (int i = 0; i < 50; ++i)
            reg.addParameter({ ArgTypeEnum::Selector, "目标", "Face", "" });
    }
    std::any execute(systems::feature::FeatureContext& ctx) override
    {
        return ctx.model.addModel("undo fixture", { });
    }
};
QGuiApplication& application()
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    static int argc = 1;
    static char name[] = "TestUndoQml";
    static char* argv[] = { name, nullptr };
    static QGuiApplication app(argc, argv);
    return app;
}
std::unique_ptr<QObject> load(QQmlEngine& engine, const char* file, const QVariantMap& properties = { })
{
    const QUrl url(QString("qrc:/undo-ui/") + file);
    QQmlComponent component(&engine);
    if (QString(file) == "ObjectTree.qml") {
        QFile source(":" + url.path());
        REQUIRE(source.open(QIODevice::ReadOnly));
        component.setData("import UndoUi 1.0\n" + source.readAll(), url);
    } else {
        component.loadUrl(url);
    }
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> object(component.createWithInitialProperties(properties));
    INFO(component.errorString().toStdString());
    REQUIRE(object);
    return object;
}
struct QmlFixture {
    QTemporaryDir directory;
    std::string executable;
    QQmlEngine engine;
    std::unique_ptr<QObject> session;
    std::unique_ptr<QObject> sidebar;
    std::unique_ptr<QObject> tree;
    std::unique_ptr<QObject> viewport;
    QModelManager* manager;
    QObject* app;
    QObject* selection_state;

    QmlFixture()
    {
        static const int tree_type = qmlRegisterType<TreeModel>("UndoUi", 1, 0, "TreeModel");
        static const int theme_type = qmlRegisterSingletonType(QUrl("qrc:/undo-ui/Theme.qml"), "UndoUi", 1, 0, "Theme");
        REQUIRE(directory.isValid());
        executable = (directory.path() + "/isolated/Test.exe").toStdString();
        QModelManager::argv0 = executable;
        engine.rootContext()->setContextProperty("Theme", engine.singletonInstance<QObject*>(theme_type));
        session = load(engine, "OperationSession.qml");
        sidebar = load(engine, "SideBar.qml", { { "session", QVariant::fromValue(session.get()) } });
        tree = load(engine, "ObjectTree.qml");
        viewport = load(engine, "CentralRenderArea.qml");
        manager = engine.singletonInstance<QModelManager*>("app.model", "QModelManager");
        app = engine.singletonInstance<QObject*>("app.core", "App");
        REQUIRE(manager);
        REQUIRE(app);
        selection_state = app->property("selection").value<QObject*>();
        REQUIRE(selection_state);
    }
    ~QmlFixture()
    {
        app->setProperty("activeOperation", QVariant::fromValue(QJSValue(QJSValue::NullValue)));
        QModelManager::argv0 = { };
    }
};

// 处理同步显隐及选择的界面收尾；异步结构变化另行等待目标状态。
void pumpEvents()
{
    QCoreApplication::processEvents();
}

}

TEST_CASE("Actual QML controls mesh cell types and retains counts, state and expansion", "[QML][visibility][mesh-types]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    auto component = std::make_unique<ComponentData>();
    component->geometry = std::make_unique<GeometryData>();
    component->geometry->setRootShape(GeometryBuilder::makeBox(0, 0, 0, 1, 1, 1));
    component->mesh = std::make_unique<MeshData>();
    auto& mesh = *component->mesh;
    mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 },
        { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } };
    mesh.vertex_count_ = 8;
    mesh.edge_vertices_ = { 0, 1 };
    mesh.face_vertices_ = { 0, 1, 2, 0, 1, 2, 3 };
    mesh.face_vertices_offset_ = { 0, 3, 7 };
    mesh.solid_types_ = { 12 };
    mesh.solid_vertices_ = { 0, 1, 2, 3, 4, 5, 6, 7 };
    mesh.solid_vertices_offset_ = { 0, 8 };
    mesh.solid_faces_offset_ = { 0, 0 };
    ComponentDatas components;
    components.push_back(std::move(component));
    const auto model_id = model.addModel("mixed types", std::move(components));
    const auto id = model.modelById(model_id)->componentIds().front();
    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QRenderWindow*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());
    // 普通摘要只提供轻量总量；类型列表必须通过详细查询获取。
    const auto summary = f.manager->getModelQuery()->getMeshSummary(id);
    CHECK(summary["face_count"].toInt() == 2);
    CHECK_FALSE(summary.contains("face_types"));
    CHECK_FALSE(summary.contains("solid_types"));
    // 没有管线接收请求时，模型、组件、网格、维度和类型均不能乐观修改自身状态。
    TreeModel pending_tree;
    pending_tree.setModelQuery(f.manager->getModelQuery());
    REQUIRE(pending_tree.refresh());
    int pending_requests = 0;
    QObject::connect(&pending_tree, &TreeModel::visibilityRequested, &pending_tree,
        [&](int, int, bool) { ++pending_requests; });
    QObject::connect(&pending_tree, &TreeModel::meshCellVisibilityRequested, &pending_tree,
        [&](int, int, int, bool) { ++pending_requests; });
    auto pending_index = pending_tree.index(0, 0);
    for (int depth = 0; depth < 5; ++depth) {
        REQUIRE(pending_index.isValid());
        REQUIRE(pending_tree.requestVisibility(pending_index, false));
        CHECK(pending_tree.data(pending_index, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);
        pending_index = pending_tree.index(0, 0, pending_index);
    }
    pending_tree.requestAllVisibility(false);
    CHECK(pending_requests == 6);
    pending_tree.syncComponentVisibility(id, false, false, { }, { });
    CHECK_FALSE(pending_tree.data(pending_tree.index(0, 0), TreeModel::IsVisibleRole).toBool());
    pending_tree.requestAllVisibility(true);
    CHECK_FALSE(pending_tree.data(pending_tree.index(0, 0), TreeModel::IsVisibleRole).toBool());
    // 完整回传和后续对账都必须同时保留总开关与两维类型过滤。
    TreeModel early_tree;
    early_tree.setModelQuery(f.manager->getModelQuery());
    early_tree.syncComponentVisibility(id, true, false, { 5 }, { 12 });
    REQUIRE(early_tree.refresh());
    const auto early_mesh = early_tree.index(0, 0, early_tree.findIndexByNodeId(id, 1));
    const auto early_faces = early_tree.index(0, 0, early_mesh);
    const auto early_volumes = early_tree.index(1, 0, early_mesh);
    REQUIRE(early_mesh.isValid());
    REQUIRE(early_tree.rowCount(early_faces) == 2);
    REQUIRE(early_tree.data(early_volumes, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D3));
    REQUIRE(early_tree.rowCount(early_volumes) == 1);
    CHECK_FALSE(early_tree.data(early_tree.index(0, 0, early_faces), TreeModel::IsVisibleRole).toBool());
    CHECK(early_tree.data(early_tree.index(1, 0, early_faces), TreeModel::IsVisibleRole).toBool());
    CHECK_FALSE(early_tree.data(early_tree.index(0, 0, early_volumes), TreeModel::IsVisibleRole).toBool());
    CHECK(early_tree.data(early_volumes, TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
    CHECK(early_tree.data(early_mesh, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    // 删除和恢复 Mesh 会替换子树，查找时必须先确认中间节点存在。
    const auto face_group = [&]() -> QModelIndex {
        const auto component = tree->findIndexByNodeId(id, 1);
        if (!component.isValid())
            return { };
        const auto mesh = tree->index(0, 0, component);
        if (!mesh.isValid() || tree->data(mesh, TreeModel::NodeTypeRole).toInt() != static_cast<int>(TreeNode::NodeType::Mesh))
            return { };
        return tree->index(0, 0, mesh);
    };
    auto faces = face_group();
    REQUIRE(tree->rowCount(faces) == 2);
    auto triangle = tree->index(0, 0, faces);
    CHECK(tree->data(triangle, TreeModel::NameRole).toString() == "三角形");
    CHECK(tree->data(triangle, TreeModel::NumberRole).toString() == "1");
    CHECK(tree->data(triangle, TreeModel::CanToggleVisibilityRole).toBool());
    const QPersistentModelIndex retained_triangle(triangle);
    {
        // 第一次展示通知就应包含类型过滤，且组件不能因拆分回传而重复通知。
        const auto component_index = tree->findIndexByNodeId(id, 1);
        int component_updates = 0;
        const auto connection = QObject::connect(tree, &QAbstractItemModel::dataChanged, tree,
            [&](const QModelIndex& first, const QModelIndex&, const QList<int>&) {
                if (first == component_index) {
                    ++component_updates;
                    CHECK_FALSE(tree->data(triangle, TreeModel::IsVisibleRole).toBool());
                    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
                }
            });
        const auto disconnect = qScopeGuard([&] { QObject::disconnect(connection); });
        REQUIRE(tree->requestVisibility(triangle, false));
        CHECK(component_updates == 1);
    }
    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    CHECK(tree->data(faces, TreeModel::NumberRole).toString() == "2");

    QQuickWindow host;
    host.resize(360, 600);
    auto* tree_page = qobject_cast<QQuickItem*>(f.tree.get());
    tree_page->setParentItem(host.contentItem());
    tree_page->setSize(QSizeF(360, 600));
    const auto cleanup = qScopeGuard([&] { host.hide(); tree_page->setParentItem(nullptr); });
    host.show();
    QCoreApplication::processEvents();
    auto* view = f.tree->findChild<QObject*>("objectTreeView");
    REQUIRE(view);
    REQUIRE(QMetaObject::invokeMethod(view, "expandRecursively", Q_ARG(int, -1), Q_ARG(int, -1)));
    REQUIRE(QMetaObject::invokeMethod(view, "forceLayout"));
    const int rows = view->property("rows").toInt();
    REQUIRE(rows > 5);
    REQUIRE(tree->refresh());
    QCoreApplication::processEvents();
    REQUIRE(QMetaObject::invokeMethod(view, "forceLayout"));
    CHECK(view->property("rows").toInt() == rows);
    faces = face_group();
    triangle = tree->index(0, 0, faces);
    REQUIRE(retained_triangle.isValid());
    CHECK(retained_triangle == triangle);
    CHECK_FALSE(tree->data(triangle, TreeModel::IsVisibleRole).toBool());

    // 维度批量操作和视口“显示全部”都必须回传正确的叶节点状态。
    REQUIRE(tree->requestVisibility(faces, false));
    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
    REQUIRE(tree->requestVisibility(triangle, true));
    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    const auto volumes = tree->index(1, 0, tree->parent(faces));
    REQUIRE(tree->data(volumes, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D3));
    REQUIRE(tree->rowCount(volumes) == 1);
    REQUIRE(tree->requestVisibility(volumes, false));
    CHECK_FALSE(tree->data(tree->index(0, 0, volumes), TreeModel::IsVisibleRole).toBool());
    viewport->showAll();
    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);
    CHECK(tree->data(volumes, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);
    CHECK(tree->data(tree->index(0, 0, volumes), TreeModel::IsVisibleRole).toBool());
    viewport->setMeshVisibility(id, false);
    REQUIRE(tree->requestVisibility(triangle, true));
    CHECK(tree->data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    CHECK(tree->data(volumes, TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
    viewport->showAll();
    // 两个维度全隐时，独立线仍由 Mesh 总开关控制，父级必须显示部分状态。
    viewport->setMeshCellVisibility(id, 2, -1, false);
    viewport->setMeshCellVisibility(id, 3, -1, false);
    CHECK(tree->data(tree->parent(faces), TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    CHECK(tree->data(tree->findIndexByNodeId(id, 1), TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    viewport->setMeshVisibility(id, false);
    CHECK(tree->data(tree->parent(faces), TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
    viewport->showAll();
    // 整组件切换只回传一次最终结果；显示时同时清除两个维度的类型过滤。
    viewport->setMeshCellVisibility(id, 2, 5, false);
    viewport->setMeshCellVisibility(id, 3, 12, false);
    {
        int reports = 0;
        bool expected_visible = false;
        const auto connection = QObject::connect(viewport, &QRenderWindow::componentVisibilityChanged, viewport,
            [&](Index component_id, bool mesh_visible, bool geometry_visible,
                const QVariantList& hidden_faces, const QVariantList& hidden_solids) {
                CHECK(component_id == id);
                CHECK(mesh_visible == expected_visible);
                CHECK(geometry_visible == expected_visible);
                CHECK(hidden_faces == (expected_visible ? QVariantList { } : QVariantList { 5 }));
                CHECK(hidden_solids == (expected_visible ? QVariantList { } : QVariantList { 12 }));
                ++reports;
            });
        const auto disconnect = qScopeGuard([&] { QObject::disconnect(connection); });
        const auto component_index = tree->findIndexByNodeId(id, 1);
        REQUIRE(tree->requestVisibility(component_index, false));
        CHECK(reports == 1);
        CHECK(tree->data(component_index, TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
        reports = 0;
        expected_visible = true;
        REQUIRE(tree->requestVisibility(component_index, true));
        CHECK(reports == 1);
        CHECK(tree->data(component_index, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);
    }
    REQUIRE(tree->requestVisibility(triangle, false));
    model.markComponentDirty(id);
    mesh.face_vertices_ = { 0, 1, 2, 3, 0, 1, 2, 3 };
    mesh.face_vertices_offset_ = { 0, 4, 8 };
    model.flushNotifications();
    REQUIRE(waitForCondition([&] {
        const auto group = face_group();
        if (!group.isValid() || tree->rowCount(group) != 1)
            return false;
        const auto leaf = tree->index(0, 0, group);
        return tree->data(leaf, TreeModel::NameRole).toString() == "四边形"
            && tree->data(leaf, TreeModel::NumberRole).toString() == "2";
    }));
    CHECK_FALSE(retained_triangle.isValid());
    faces = face_group();
    REQUIRE(tree->rowCount(faces) == 1);
    const auto quad = tree->index(0, 0, faces);
    CHECK(tree->data(quad, TreeModel::NameRole).toString() == "四边形");
    CHECK(tree->data(quad, TreeModel::NumberRole).toString() == "2");
    CHECK(tree->data(quad, TreeModel::IsVisibleRole).toBool());

    // 真正移除 Mesh 后等待整树重建，再恢复同一组件，不能沿用已销毁管线的类型过滤。
    REQUIRE(tree->requestVisibility(quad, false));
    auto replacement_mesh = std::make_unique<MeshData>();
    replacement_mesh->vertex_positions_ = mesh.vertex_positions_;
    replacement_mesh->vertex_count_ = mesh.vertex_count_;
    replacement_mesh->face_vertices_ = mesh.face_vertices_;
    replacement_mesh->face_vertices_offset_ = mesh.face_vertices_offset_;
    auto component_operator = model.getComponentOperator(id);
    REQUIRE(component_operator);
    component_operator->removeMesh();
    model.flushNotifications();
    REQUIRE(waitForCondition([&] {
        const auto component = tree->findIndexByNodeId(id, 1);
        return component.isValid() && tree->rowCount(component) == 1
            && tree->data(tree->index(0, 0, component), TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Geometry);
    }));
    auto component_index = tree->findIndexByNodeId(id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(tree->rowCount(component_index) == 1);
    REQUIRE(tree->data(tree->index(0, 0, component_index), TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::Geometry));
    component_operator->replaceMesh(std::move(replacement_mesh));
    model.flushNotifications();
    REQUIRE(waitForCondition([&] {
        const auto component = tree->findIndexByNodeId(id, 1);
        const auto group = face_group();
        if (!component.isValid() || tree->rowCount(component) != 2 || !group.isValid() || tree->rowCount(group) != 1)
            return false;
        const auto leaf = tree->index(0, 0, group);
        return tree->data(group, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D2)
            && tree->data(leaf, TreeModel::NameRole).toString() == "四边形"
            && tree->data(leaf, TreeModel::NumberRole).toString() == "2"
            && tree->data(leaf, TreeModel::IsVisibleRole).toBool();
    }));
    component_index = tree->findIndexByNodeId(id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(tree->rowCount(component_index) == 2);
    const auto restored_mesh = tree->index(0, 0, component_index);
    REQUIRE(tree->data(restored_mesh, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Mesh));
    faces = face_group();
    REQUIRE(tree->data(faces, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D2));
    REQUIRE(tree->rowCount(faces) == 1);
    const auto restored_quad = tree->index(0, 0, faces);
    CHECK(tree->data(restored_quad, TreeModel::NameRole).toString() == "四边形");
    CHECK(tree->data(restored_quad, TreeModel::NumberRole).toString() == "2");
    CHECK(tree->data(restored_quad, TreeModel::IsVisibleRole).toBool());
}

//! @brief 全局请求覆盖未入树模型；相同查询保留回传，切换查询隔离过滤与统计。
TEST_CASE("TreeModel scopes cell-type state and global visibility to the query", "[QML][visibility][mesh-types]")
{
    application();
    // 两个独立模型层使用相同组件身份，但三角形数量不同。
    const auto add_triangles = [](ModelLayer& model, int face_count) {
        auto component = std::make_unique<ComponentData>();
        component->mesh = std::make_unique<MeshData>();
        auto& mesh = *component->mesh;
        mesh.vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
        mesh.vertex_count_ = 3;
        mesh.face_vertices_offset_ = { 0 };
        for (int face = 0; face < face_count; ++face) {
            mesh.face_vertices_.insert(mesh.face_vertices_.end(), { 0, 1, 2 });
            mesh.face_vertices_offset_.push_back(static_cast<Index>(mesh.face_vertices_.size()));
        }
        ComponentDatas components;
        components.push_back(std::move(component));
        const Index model_id = model.addModel("query fixture", std::move(components));
        return model.modelById(model_id)->componentIds().front();
    };
    ModelLayer model_a;
    ModelLayer model_b;
    session::SessionQuery native_a(model_a);
    session::SessionQuery native_b(model_b);
    QModelQuery query_a(&native_a);
    QModelQuery query_b(&native_b);
    TreeModel tree;
    tree.setModelQuery(&query_a);
    const Index component_a = add_triangles(model_a, 1);
    const Index component_b = add_triangles(model_b, 2);
    REQUIRE(component_a == 0);
    REQUIRE(component_b == component_a);
    {
        // 展示树尚未刷新时，全局显隐仍必须作用于查询中已存在的模型。
        REQUIRE(tree.rowCount() == 0);
        int requests = 0;
        bool expected_visible = false;
        const auto connection = QObject::connect(&tree, &TreeModel::visibilityRequested, &tree,
            [&](int node_type, int object_id, bool visible) {
                CHECK(node_type == static_cast<int>(TreeNode::NodeType::Model));
                CHECK(object_id == query_a.findModelIdByComponent(component_a));
                CHECK(visible == expected_visible);
                ++requests;
            });
        const auto disconnect = qScopeGuard([&] { QObject::disconnect(connection); });
        tree.requestAllVisibility(false);
        CHECK(requests == 1);
        expected_visible = true;
        tree.requestAllVisibility(true);
        CHECK(requests == 2);
        CHECK(tree.rowCount() == 0);
    }
    tree.syncComponentVisibility(component_a, false, false, { 5 }, { });
    REQUIRE(tree.refresh());

    // 先重复赋值同一查询，再切到相同组件身份的新查询，逐次重定位重建后的节点。
    for (auto* query : { &query_a, &query_b }) {
        tree.setModelQuery(query);
        REQUIRE(tree.refresh());
        const auto component = tree.findIndexByNodeId(component_a, 1);
        REQUIRE(component.isValid());
        const auto mesh = tree.index(0, 0, component);
        REQUIRE(tree.data(mesh, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Mesh));
        const auto faces = tree.index(0, 0, mesh);
        REQUIRE(tree.data(faces, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D2));
        REQUIRE(tree.rowCount(faces) == 1);
        const auto triangle = tree.index(0, 0, faces);
        CHECK(tree.data(triangle, TreeModel::NameRole).toString() == "三角形");
        CHECK(tree.data(triangle, TreeModel::NumberRole).toString() == (query == &query_a ? "1" : "2"));
        CHECK(tree.data(mesh, TreeModel::IsVisibleRole).toBool() == (query == &query_b));
        CHECK(tree.data(triangle, TreeModel::IsVisibleRole).toBool() == (query == &query_b));
    }
}

TEST_CASE("Actual QML synchronizes reversed mesh and geometry visibility across tree refresh", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    bool empty_component = false;
    SECTION("mesh and geometry")
    {
        component->mesh = std::make_unique<MeshData>();
        component->geometry = std::make_unique<GeometryData>();
    }
    SECTION("empty component")
    {
        empty_component = true;
    }
    components.push_back(std::move(component));
    const Index model_id = model.addModel("visibility fixture", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds()[0];
    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QQuickVTKItem*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());

    for (auto [mesh_visible, geometry_visible] : { std::make_pair(true, false),
             std::make_pair(false, false), std::make_pair(false, true), std::make_pair(true, true) }) {
        // 触发实际视口信号，覆盖 CentralRenderArea 到 ObjectTree 的回传链路。
        REQUIRE(QMetaObject::invokeMethod(viewport, "componentVisibilityChanged",
            Q_ARG(Index, component_id), Q_ARG(bool, mesh_visible), Q_ARG(bool, geometry_visible),
            Q_ARG(QVariantList, QVariantList { }), Q_ARG(QVariantList, QVariantList { })));
        for (int round = 0; round < 2; ++round) {
            // 第二轮只验证重建后的状态，不再追加没有后续断言的刷新。
            if (round == 1)
                REQUIRE(tree->refresh());
            const auto index = tree->findIndexByNodeId(component_id, 1);
            REQUIRE(index.isValid());
            CHECK(tree->data(index, TreeModel::IsVisibleRole).toBool() == (mesh_visible || geometry_visible));
            const int expected_state = mesh_visible == geometry_visible
                ? (mesh_visible ? Qt::Checked : Qt::Unchecked)
                : (empty_component ? Qt::Checked : Qt::PartiallyChecked);
            CHECK(tree->data(index, TreeModel::VisibilityStateRole).toInt() == expected_state);
            CHECK(tree->data(tree->parent(index), TreeModel::IsVisibleRole).toBool() == (mesh_visible || geometry_visible));
            CHECK(tree->data(tree->parent(index), TreeModel::VisibilityStateRole).toInt() == expected_state);
            REQUIRE(tree->rowCount(index) == (empty_component ? 0 : 2));
            for (int i = 0; i < tree->rowCount(index); ++i) {
                const auto child = tree->index(i, 0, index);
                const bool is_mesh = tree->data(child, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Mesh);
                CHECK(tree->data(child, TreeModel::IsVisibleRole).toBool() == (is_mesh ? mesh_visible : geometry_visible));
            }
        }
    }
}

TEST_CASE("Actual QML keeps reported visibility when a subtype re-enters the tree", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("visibility restore", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds()[0];
    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QQuickVTKItem*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());

    const auto report = [&](bool mesh_visible, bool geometry_visible) {
        REQUIRE(QMetaObject::invokeMethod(viewport, "componentVisibilityChanged",
            Q_ARG(Index, component_id), Q_ARG(bool, mesh_visible), Q_ARG(bool, geometry_visible),
            Q_ARG(QVariantList, QVariantList { }), Q_ARG(QVariantList, QVariantList { })));
    };
    const auto subtype_visible = [&](TreeNode::NodeType type) {
        const QModelIndex component_index = tree->findIndexByNodeId(component_id, 1);
        REQUIRE(component_index.isValid());
        for (int i = 0; i < tree->rowCount(component_index); ++i) {
            const QModelIndex child = tree->index(i, 0, component_index);
            if (tree->data(child, TreeModel::NodeTypeRole).toInt() == static_cast<int>(type))
                return tree->data(child, TreeModel::IsVisibleRole).toBool();
        }
        return false;
    };

    // 隐藏几何：完整二元结果一次应用。
    report(true, false);
    CHECK(subtype_visible(TreeNode::NodeType::Mesh));
    CHECK_FALSE(subtype_visible(TreeNode::NodeType::Geometry));

    // 删除网格并等待结构同步完成，树中只剩隐藏的几何。
    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->removeMesh();
    model.flushNotifications();
    REQUIRE(waitForCondition([&] {
        const QModelIndex idx = tree->findIndexByNodeId(component_id, 1);
        return idx.isValid() && tree->rowCount(idx) == 1
            && tree->data(tree->index(0, 0, idx), TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Geometry)
            && !tree->data(idx, TreeModel::IsVisibleRole).toBool();
    }));
    CHECK_FALSE(tree->data(tree->findIndexByNodeId(component_id, 1), TreeModel::IsVisibleRole).toBool());

    // 撤销恢复：结构同步尚未执行时回传"网格可见、几何隐藏"，创建后不得被默认值覆盖。
    component_operator->replaceMesh(std::make_unique<MeshData>());
    model.flushNotifications();
    report(true, false);
    REQUIRE(waitForCondition([&] {
        const QModelIndex idx = tree->findIndexByNodeId(component_id, 1);
        if (!idx.isValid() || tree->rowCount(idx) != 2)
            return false;
        for (int i = 0; i < tree->rowCount(idx); ++i) {
            const QModelIndex child = tree->index(i, 0, idx);
            if (tree->data(child, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::Mesh))
                return tree->data(child, TreeModel::IsVisibleRole).toBool();
        }
        return false;
    }));

    CHECK(subtype_visible(TreeNode::NodeType::Mesh));
    CHECK_FALSE(subtype_visible(TreeNode::NodeType::Geometry));
    CHECK(tree->data(tree->findIndexByNodeId(component_id, 1), TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("Actual QML applies hidden state reported before a component enters the tree", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    ComponentDatas components;
    components.push_back(std::make_unique<ComponentData>());
    const Index model_id = model.addModel("pending component", std::move(components));
    auto* tree = f.tree->findChild<TreeModel*>();
    REQUIRE(tree);
    REQUIRE(tree->refresh());

    // 组件已存在于模型与视口，但合并刷新尚未把它加入对象树。
    auto model_operator = model.getModelOperator(model_id);
    REQUIRE(model_operator);
    auto created = std::make_unique<ComponentData>();
    created->geometry = std::make_unique<GeometryData>();
    const Index component_id = model_operator->addGeometryComponent(std::move(created));
    REQUIRE_FALSE(tree->findIndexByNodeId(component_id, 1).isValid());

    REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "hideAllNodes"));
    REQUIRE(waitForCondition([&] {
        const QModelIndex idx = tree->findIndexByNodeId(component_id, 1);
        return idx.isValid() && !tree->data(idx, TreeModel::IsVisibleRole).toBool();
    }));

    const QModelIndex component_index = tree->findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    CHECK_FALSE(tree->data(component_index, TreeModel::IsVisibleRole).toBool());
    REQUIRE(tree->rowCount(component_index) == 1);
    CHECK_FALSE(tree->data(tree->index(0, 0, component_index), TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("Actual QML refreshes component tri-state when one subtype changes", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    component->geometry = std::make_unique<GeometryData>();
    component->geometry->setRootShape(GeometryBuilder::makeBox(0.0, 0.0, 0.0, 1.0, 1.0, 1.0));
    components.push_back(std::move(component));
    const Index model_id = model.addModel("tri-state fixture", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();

    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QRenderWindow*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());
    viewport->onComponentChanged(component_id);

    const QModelIndex component_index = tree->findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    int visibility_updates = 0;
    QObject::connect(tree, &QAbstractItemModel::dataChanged, tree,
        [&](const QModelIndex& first, const QModelIndex&, const QList<int>& roles) {
            if (first == component_index && roles.contains(TreeModel::VisibilityStateRole))
                ++visibility_updates;
        });

    // 只隐藏几何：组件布尔显隐仍为可见，但三态必须变为部分显示并通知组件行。
    viewport->setGeometryVisibility(component_id, false);
    CHECK(tree->data(component_index, TreeModel::IsVisibleRole).toBool());
    CHECK(tree->data(component_index, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    CHECK(visibility_updates >= 1);
}

TEST_CASE("Actual QML keeps all show/hide state consistent across repeated toggles", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);

    ComponentDatas components;
    auto mesh_geometry = std::make_unique<ComponentData>();
    mesh_geometry->mesh = std::make_unique<MeshData>();
    mesh_geometry->geometry = std::make_unique<GeometryData>();
    mesh_geometry->geometry->setRootShape(GeometryBuilder::makeBox(0.0, 0.0, 0.0, 1.0, 1.0, 1.0));
    components.push_back(std::move(mesh_geometry));

    auto geometry_only = std::make_unique<ComponentData>();
    geometry_only->geometry = std::make_unique<GeometryData>();
    geometry_only->geometry->setRootShape(GeometryBuilder::makeBox(2.0, 0.0, 0.0, 1.0, 1.0, 1.0));
    components.push_back(std::move(geometry_only));

    auto mesh_only = std::make_unique<ComponentData>();
    mesh_only->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(mesh_only));

    const Index model_id = model.addModel("toggle fixture", std::move(components));
    const auto component_ids = model.modelById(model_id)->componentIds();
    REQUIRE(component_ids.size() == 3);

    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QRenderWindow*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());
    for (Index component_id : component_ids)
        viewport->onComponentChanged(component_id);

    std::map<Index, std::pair<bool, bool>> last;
    QObject::connect(viewport, &QRenderWindow::componentVisibilityChanged, viewport,
        [&last](Index component_id, bool mesh_visible, bool geometry_visible) {
            last[component_id] = { mesh_visible, geometry_visible };
        });

    const auto check_state = [&](bool visible) {
        const QModelIndex model_index = tree->findIndexByNodeId(model_id, 0);
        REQUIRE(model_index.isValid());
        CHECK(tree->data(model_index, TreeModel::IsVisibleRole).toBool() == visible);
        CHECK(tree->data(model_index, TreeModel::VisibilityStateRole).toInt()
            == (visible ? Qt::Checked : Qt::Unchecked));
        for (Index component_id : component_ids) {
            const QModelIndex component_index = tree->findIndexByNodeId(component_id, 1);
            REQUIRE(component_index.isValid());
            CHECK(tree->data(component_index, TreeModel::IsVisibleRole).toBool() == visible);
            CHECK(tree->data(component_index, TreeModel::VisibilityStateRole).toInt()
                == (visible ? Qt::Checked : Qt::Unchecked));
            const ComponentData* component = model.findComponent(component_id);
            REQUIRE(component);
            REQUIRE(last.contains(component_id));
            CHECK(last.at(component_id)
                == std::make_pair(static_cast<bool>(component->mesh) && visible,
                                  static_cast<bool>(component->geometry) && visible));
        }
    };

    for (int cycle = 0; cycle < 4; ++cycle) {
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "hideAllNodes"));
        pumpEvents();
        check_state(false);
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "showAllNodes"));
        pumpEvents();
        check_state(true);
    }
}

//! @brief QML 只验证真实入口的目标范围；隐藏面恢复由视口及数据管线测试覆盖。
TEST_CASE("Actual QML visibility entries dispatch to the intended components", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    const auto add_model = [&](int component_count) {
        ComponentDatas components;
        for (int i = 0; i < component_count; ++i) {
            auto component = std::make_unique<ComponentData>();
            component->mesh = std::make_unique<MeshData>();
            components.push_back(std::move(component));
        }
        return model.addModel("visibility fixture", std::move(components));
    };
    const Index model_id = add_model(2);
    const Index other_model_id = add_model(1);
    const auto component_ids = model.modelById(model_id)->componentIds();
    const Index id = component_ids[0];
    const Index second_id = component_ids[1];
    const Index other_id = model.modelById(other_model_id)->componentIds()[0];
    auto* tree = f.tree->findChild<TreeModel*>();
    auto* viewport = f.viewport->findChild<QRenderWindow*>();
    REQUIRE(tree);
    REQUIRE(viewport);
    REQUIRE(tree->refresh());
    // 只建立 GUI 显隐状态；视口不挂入窗口，因此不会创建 VTK/OpenGL 场景。
    for (Index component_id : { id, second_id, other_id }) {
        auto data = f.manager->getModelQuery()->getMeshDataByComponent(component_id);
        REQUIRE(data);
        viewport->loadMeshData(component_id, *data);
        viewport->setMeshVisibility(component_id, false);
    }
    REQUIRE(viewport->window() == nullptr);
    std::map<Index, std::pair<bool, bool>> notifications;
    QObject::connect(viewport, &QRenderWindow::componentVisibilityChanged, viewport,
                     [&notifications](Index component_id, bool mesh_visible, bool geometry_visible) {
                         notifications[component_id] = { mesh_visible, geometry_visible };
                     });
    QString show_entry;
    bool show_scene = false;
    bool show_model = false;
    bool isolate = false;
    SECTION("object tree toolbar")
    {
        show_scene = true;
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "showAllNodes"));
    }
    SECTION("viewport context menu")
    {
        show_scene = true;
        auto* menu = f.viewport->findChild<QObject*>("viewportVisibilityMenu");
        REQUIRE(menu);
        QObject* show_all = nullptr;
        for (auto* item : menu->findChildren<QObject*>()) {
            if (item->property("shown").isValid() && item->property("text").toString() == "全部显示")
                show_all = item;
        }
        REQUIRE(show_all);
        REQUIRE(QMetaObject::invokeMethod(show_all, "triggered"));
    }
    SECTION("object tree component show") { show_entry = QString("showNode-1-%1").arg(id); }
    SECTION("object tree mesh show") { show_entry = QString("showNode-2-%1").arg(id); }
    SECTION("object tree model show")
    {
        show_model = true;
        show_entry = QString("showNode-0-%1").arg(model_id);
    }
    SECTION("object tree component isolation")
    {
        isolate = true;
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "isolateNode", Q_ARG(QVariant, id)));
    }
    SECTION("object tree mesh isolation")
    {
        isolate = true;
        const auto mesh_index = tree->index(0, 0, tree->findIndexByNodeId(id, 1));
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "isolateSubNode",
            Q_ARG(QVariant, tree->data(mesh_index, TreeModel::NodeIdRole)),
            Q_ARG(QVariant, static_cast<int>(TreeNode::NodeType::Mesh)), Q_ARG(QVariant, id)));
    }
    if (!show_entry.isEmpty()) {
        // 软件场景图仅布局对象树，保留真实菜单的创建、可见性和触发接线检查。
        QQuickWindow host;
        host.resize(300, 600);
        auto* tree_page = qobject_cast<QQuickItem*>(f.tree.get());
        REQUIRE(tree_page);
        tree_page->setParentItem(host.contentItem());
        tree_page->setSize(QSizeF(300, 600));
        const auto cleanup = qScopeGuard([&] {
            host.hide();
            tree_page->setParentItem(nullptr);
        });
        host.show();
        QCoreApplication::processEvents();
        auto* tree_view = f.tree->findChild<QObject*>("objectTreeView");
        REQUIRE(tree_view);
        REQUIRE(QMetaObject::invokeMethod(tree_view, "expandRecursively", Q_ARG(int, -1), Q_ARG(int, -1)));
        REQUIRE(QMetaObject::invokeMethod(tree_view, "forceLayout"));
        auto node_index = tree->findIndexByNodeId(id, 1);
        if (show_model)
            node_index = node_index.parent();
        else if (show_entry.startsWith("showNode-2-"))
            node_index = tree->index(0, 0, node_index);
        QQuickItem* delegate = nullptr;
        REQUIRE(QMetaObject::invokeMethod(tree_view, "itemAtIndex",
            Q_RETURN_ARG(QQuickItem*, delegate), Q_ARG(QModelIndex, node_index)));
        REQUIRE(delegate);
        auto* show = delegate->findChild<QObject*>(show_entry);
        REQUIRE(show);
        CHECK(show->property("text").toString() == "显示");
        auto* menu = show->property("menu").value<QObject*>();
        REQUIRE(menu);
        REQUIRE(QMetaObject::invokeMethod(menu, "open"));
        QCoreApplication::processEvents();
        CHECK(show->property("visible").toBool());
        CHECK(show->property("height").toDouble() > 0);
        REQUIRE(QMetaObject::invokeMethod(show, "triggered"));
        REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    }
    const auto check_visibility = [&](Index component_id, bool expected) {
        const auto index = tree->findIndexByNodeId(component_id, 1);
        CHECK(tree->data(index, TreeModel::IsVisibleRole).toBool() == expected);
        CHECK(notifications.contains(component_id) == (expected || isolate));
        if (expected || isolate)
            CHECK(notifications.at(component_id) == std::make_pair(expected, false));
    };
    check_visibility(id, true);
    check_visibility(second_id, show_scene || show_model);
    check_visibility(other_id, show_scene);
    REQUIRE(viewport->window() == nullptr);
    if (show_scene) {
        notifications.clear();
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "reverseDisplayed"));
        REQUIRE(notifications.size() == 3);
        for (const auto& [component_id, visibility] : notifications) {
            CHECK(visibility == std::make_pair(false, false));
            CHECK_FALSE(tree->data(tree->findIndexByNodeId(component_id, 1), TreeModel::IsVisibleRole).toBool());
        }
    }
}

TEST_CASE("Actual QML aligns face and component visibility menu entries", "[QML][visibility]")
{
    application();
    QmlFixture f;
    auto* menu = f.viewport->findChild<QObject*>("viewportVisibilityMenu");
    REQUIRE(menu);
    std::map<QString, QObject*> items;
    for (auto* item : menu->findChildren<QObject*>()) {
        if (item->property("shown").isValid()) {
            const auto text = item->property("text").toString();
            REQUIRE(items.count(text) == 0);
            items[text] = item;
        }
    }
    REQUIRE(items.size() == 6);
    for (const auto& mode : { QString("Face"), QString("Component") }) {
        f.selection_state->setProperty("selectMode", mode);
        for (bool has_picks : { false, true }) {
            // 传入真实 QSelection，覆盖 C++ 选择快照到 QML 菜单的判断路径。
            auto data = std::make_unique<Selection>();
            data->type = mode == "Face" ? ElementEnum::Face : ElementEnum::Component;
            data->component_id = 7;
            if (has_picks)
                data->ids = { 0, 1 };
            QSelection selection(std::move(data));
            REQUIRE(QMetaObject::invokeMethod(menu, "refreshSelection",
                Q_ARG(QVariant, QVariant::fromValue(&selection))));
            CHECK(menu->property("hasPicks").toBool() == has_picks);
            for (const auto& text : { QString("隐藏"), QString("显示"), QString("隔离") })
                CHECK(items.at(text)->property("shown").toBool() == has_picks);
            for (const auto& text : { QString("全部隐藏"), QString("全部显示") })
                CHECK(items.at(text)->property("shown").toBool() == !has_picks);
            CHECK(items.at("反转显示")->property("shown").toBool());
        }
    }
    // 尚未取得选择快照时也应恢复全局操作，不能保留上次菜单的选择状态。
    f.selection_state->setProperty("selectMode", "Face");
    REQUIRE(QMetaObject::invokeMethod(menu, "refreshSelection",
        Q_ARG(QVariant, QVariant::fromValue(static_cast<QObject*>(nullptr)))));
    CHECK_FALSE(menu->property("hasPicks").toBool());
    for (const auto& text : { QString("隐藏"), QString("显示"), QString("隔离") })
        CHECK_FALSE(items.at(text)->property("shown").toBool());
}

TEST_CASE("Actual QML follows successful deletion notifications and preserves selection on refusal", "[QML][undo]")
{
    application();
    QmlFixture f;
    auto* manager = f.manager;
    auto* selection_state = f.selection_state;
    auto& tree = f.tree;
    auto& model = *manager->getModelManager();
    auto* tree_model = tree->findChild<TreeModel*>();
    REQUIRE(tree_model);
    model.setUndoRecorder(nullptr);
    ComponentDatas components;
    components.push_back(std::make_unique<ComponentData>());
    components.push_back(std::make_unique<ComponentData>());
    components.push_back(std::make_unique<ComponentData>());
    const Index mid = model.addModel("fixture", std::move(components));
    const Index cid = model.modelById(mid)->componentIds()[0];
    const Index remaining_cid = model.modelById(mid)->componentIds()[1];
    const Index other_cid = model.modelById(mid)->componentIds()[2];
    selection_state->setProperty("activeModelId", mid);
    selection_state->setProperty("activeComponentId", cid);
    auto operation = model.beginWriteOperation(false);
    for (int depth = 0; depth < 2; ++depth) {
        REQUIRE(QMetaObject::invokeMethod(tree.get(), "deleteNode", Q_ARG(QVariant, depth == 0 ? mid : cid),
            Q_ARG(QVariant, depth), Q_ARG(QVariant, 0), Q_ARG(QVariant, cid)));
        CHECK(selection_state->property("activeModelId").toInt() == mid);
        CHECK(selection_state->property("activeComponentId").toInt() == cid);
        CHECK(model.findComponent(cid));
    }
    operation.reset();
    // 删除非当前项不改变选择。
    model.removeComponent(other_cid);
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == cid);
    const Index other_mid = model.addModel("other", { });
    model.removeModel(other_mid);
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == cid);
    // 直接修改模型层，验证界面响应实际删除通知，独立于对象树命令入口。
    model.removeComponent(cid);
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == remaining_cid);
    pumpEvents();
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == remaining_cid);
    // 删除最后一个组件仍保留模型选择。
    model.removeComponent(remaining_cid);
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
    pumpEvents();
    CHECK(selection_state->property("activeModelId").toInt() == mid);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
    model.removeModel(mid);
    CHECK(selection_state->property("activeModelId").toInt() == -1);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
    pumpEvents();
    CHECK(selection_state->property("activeModelId").toInt() == -1);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
    // 整体删除带组件的当前模型同样清空选择。
    ComponentDatas model_components;
    model_components.push_back(std::make_unique<ComponentData>());
    model_components.push_back(std::make_unique<ComponentData>());
    const Index selected_mid = model.addModel("selected", std::move(model_components));
    selection_state->setProperty("activeModelId", selected_mid);
    selection_state->setProperty("activeComponentId", model.modelById(selected_mid)->componentIds()[0]);
    model.removeModel(selected_mid);
    CHECK(selection_state->property("activeModelId").toInt() == -1);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
    pumpEvents();
    CHECK(selection_state->property("activeModelId").toInt() == -1);
    CHECK(selection_state->property("activeComponentId").toInt() == -1);
}

TEST_CASE("Actual QML preserves expanded rows across incremental imports and deletes", "[QML][tree]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    auto* tree_model = f.tree->findChild<TreeModel*>();
    auto* tree_view = f.tree->findChild<QObject*>("objectTreeView");
    REQUIRE(tree_model);
    REQUIRE(tree_view);

    auto make_components = [] {
        ComponentDatas components;
        auto component = std::make_unique<ComponentData>();
        component->mesh = std::make_unique<MeshData>();
        components.push_back(std::move(component));
        return components;
    };

    const Index first_model = model.addModel("first", make_components());
    const Index second_model = model.addModel("second", make_components());
    REQUIRE(tree_model->refresh());
    REQUIRE(QMetaObject::invokeMethod(tree_view, "expandRecursively",
        Q_ARG(int, -1), Q_ARG(int, -1)));
    REQUIRE(QMetaObject::invokeMethod(tree_view, "forceLayout"));
    QCoreApplication::processEvents();

    const Index target_component = model.modelById(second_model)->componentIds().front();
    auto row_of = [&](const QModelIndex& index) {
        int row = -1;
        REQUIRE(QMetaObject::invokeMethod(tree_view, "rowAtIndex",
            Q_RETURN_ARG(int, row), Q_ARG(QModelIndex, index)));
        return row;
    };
    auto is_expanded = [&](int row) {
        bool expanded = false;
        REQUIRE(QMetaObject::invokeMethod(tree_view, "isExpanded",
            Q_RETURN_ARG(bool, expanded), Q_ARG(int, row)));
        return expanded;
    };

    int resets = 0;
    QObject::connect(tree_model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    const int initial_row = row_of(tree_model->findIndexByNodeId(target_component, 1));
    REQUIRE(initial_row >= 0);
    REQUIRE(is_expanded(initial_row));

    const Index third_model = model.addModel("third", make_components());
    REQUIRE(waitForCondition([&] { return tree_model->findIndexByNodeId(third_model, 0).isValid(); }));
    CHECK(resets == 0);
    int row = row_of(tree_model->findIndexByNodeId(target_component, 1));
    REQUIRE(row >= 0);
    CHECK(is_expanded(row));

    model.removeModel(first_model);
    REQUIRE(waitForCondition([&] { return !tree_model->findIndexByNodeId(first_model, 0).isValid(); }));
    CHECK(resets == 0);
    row = row_of(tree_model->findIndexByNodeId(target_component, 1));
    REQUIRE(row >= 0);
    CHECK(is_expanded(row));

    model.removeModel(third_model);
    REQUIRE(waitForCondition([&] { return !tree_model->findIndexByNodeId(third_model, 0).isValid(); }));
    CHECK(resets == 0);
    row = row_of(tree_model->findIndexByNodeId(target_component, 1));
    REQUIRE(row >= 0);
    CHECK(is_expanded(row));
}

TEST_CASE("Actual QML expands and collapses object tree subtrees", "[QML][tree]")
{
    application();
    QmlFixture f;
    auto& model = *f.manager->getModelManager();
    model.setUndoRecorder(nullptr);
    auto* tree_model = f.tree->findChild<TreeModel*>();
    auto* tree_view = f.tree->findChild<QObject*>("objectTreeView");
    REQUIRE(tree_model);
    REQUIRE(tree_view);

    auto make_component = [](bool with_solid, bool with_geometry) {
        auto component = std::make_unique<ComponentData>();
        component->mesh = std::make_unique<MeshData>();
        // 使用真实三角形与四面体，保证递归展开确实到达单元类型叶子。
        auto& mesh = *component->mesh;
        mesh.vertex_positions_ = { { 0.0, 0.0, 0.0 }, { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };
        mesh.vertex_count_ = 4;
        mesh.face_vertices_ = { 0, 1, 2 };
        mesh.face_vertices_offset_ = { 0, 3 };
        if (with_solid) {
            mesh.solid_types_ = { 10 };
            mesh.solid_vertices_ = { 0, 1, 2, 3 };
            mesh.solid_vertices_offset_ = { 0, 4 };
        }
        if (with_geometry)
            component->geometry = std::make_unique<GeometryData>();
        return component;
    };

    ComponentDatas components_a;
    components_a.push_back(make_component(true, true));
    const Index model_a = model.addModel("subtrees-a", std::move(components_a));
    ComponentDatas components_b;
    components_b.push_back(make_component(false, false));
    const Index model_b = model.addModel("subtrees-b", std::move(components_b));
    REQUIRE(tree_model->refresh());

    const Index component_a = model.modelById(model_a)->componentIds().front();
    const Index component_b = model.modelById(model_b)->componentIds().front();
    const QModelIndex model_a_index = tree_model->findIndexByNodeId(model_a, 0);
    const QModelIndex model_b_index = tree_model->findIndexByNodeId(model_b, 0);
    const QModelIndex component_a_index = tree_model->findIndexByNodeId(component_a, 1);
    const QModelIndex component_b_index = tree_model->findIndexByNodeId(component_b, 1);
    REQUIRE(model_a_index.isValid());
    REQUIRE(model_b_index.isValid());
    REQUIRE(component_a_index.isValid());
    REQUIRE(component_b_index.isValid());
    const QModelIndex mesh_a_index = tree_model->index(0, 0, component_a_index);
    const QModelIndex mesh_b_index = tree_model->index(0, 0, component_b_index);
    REQUIRE(mesh_a_index.isValid());
    REQUIRE(mesh_b_index.isValid());
    const QModelIndex mesh_child_index = tree_model->index(0, 0, mesh_a_index);
    REQUIRE(mesh_child_index.isValid());
    const QModelIndex type_index = tree_model->index(0, 0, mesh_child_index);
    REQUIRE(type_index.isValid());

    auto settle = [&] {
        REQUIRE(QMetaObject::invokeMethod(tree_view, "forceLayout"));
        QCoreApplication::processEvents();
    };
    auto row_of = [&](const QModelIndex& index) {
        int row = -1;
        REQUIRE(QMetaObject::invokeMethod(tree_view, "rowAtIndex",
            Q_RETURN_ARG(int, row), Q_ARG(QModelIndex, index)));
        return row;
    };
    auto is_expanded = [&](int row) {
        bool expanded = false;
        REQUIRE(QMetaObject::invokeMethod(tree_view, "isExpanded",
            Q_RETURN_ARG(bool, expanded), Q_ARG(int, row)));
        return expanded;
    };
    auto rows = [&] { return tree_view->property("rows").toInt(); };
    auto expand_subtree = [&](const QModelIndex& index) {
        const int row = row_of(index);
        REQUIRE(row >= 0);
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "expandSubtree", Q_ARG(QVariant, row)));
        settle();
    };
    auto collapse_subtree = [&](const QModelIndex& index) {
        const int row = row_of(index);
        REQUIRE(row >= 0);
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "collapseSubtree", Q_ARG(QVariant, row)));
        settle();
    };
    auto expand_all = [&] {
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "expandSubtree", Q_ARG(QVariant, -1)));
        settle();
    };
    auto collapse_all = [&] {
        REQUIRE(QMetaObject::invokeMethod(f.tree.get(), "collapseSubtree", Q_ARG(QVariant, -1)));
        settle();
    };

    REQUIRE(QMetaObject::invokeMethod(tree_view, "collapseRecursively", Q_ARG(int, -1)));
    settle();
    CHECK(rows() == 2);

    // 全部展开模型子树：递归到所有叶子，但不影响其他模型。
    expand_subtree(model_a_index);
    REQUIRE(row_of(model_a_index) >= 0);
    CHECK(is_expanded(row_of(model_a_index)));
    REQUIRE(row_of(component_a_index) >= 0);
    CHECK(is_expanded(row_of(component_a_index)));
    REQUIRE(row_of(mesh_a_index) >= 0);
    CHECK(is_expanded(row_of(mesh_a_index)));
    REQUIRE(row_of(mesh_child_index) >= 0);
    CHECK(is_expanded(row_of(mesh_child_index)));
    REQUIRE(row_of(type_index) >= 0);
    CHECK_FALSE(is_expanded(row_of(type_index)));
    REQUIRE(row_of(model_b_index) >= 0);
    CHECK_FALSE(is_expanded(row_of(model_b_index)));
    CHECK(rows() == 9);

    // 折叠组件子树只收起该组件及其后代。
    collapse_subtree(component_a_index);
    REQUIRE(row_of(component_a_index) >= 0);
    CHECK_FALSE(is_expanded(row_of(component_a_index)));
    CHECK(row_of(mesh_a_index) == -1);
    CHECK(rows() == 3);

    expand_subtree(component_a_index);
    REQUIRE(row_of(mesh_a_index) >= 0);
    CHECK(is_expanded(row_of(mesh_a_index)));
    CHECK(rows() == 9);

    collapse_subtree(mesh_a_index);
    REQUIRE(row_of(mesh_a_index) >= 0);
    CHECK_FALSE(is_expanded(row_of(mesh_a_index)));
    CHECK(row_of(mesh_child_index) == -1);
    CHECK(row_of(type_index) == -1);
    CHECK(rows() == 5);

    expand_subtree(mesh_a_index);
    REQUIRE(row_of(mesh_child_index) >= 0);
    CHECK(rows() == 9);

    collapse_subtree(model_a_index);
    CHECK(row_of(component_a_index) == -1);
    CHECK(rows() == 2);

    expand_subtree(model_b_index);
    REQUIRE(row_of(model_b_index) >= 0);
    CHECK(is_expanded(row_of(model_b_index)));
    REQUIRE(row_of(component_b_index) >= 0);
    CHECK(is_expanded(row_of(component_b_index)));
    REQUIRE(row_of(mesh_b_index) >= 0);
    CHECK(is_expanded(row_of(mesh_b_index)));
    CHECK(rows() == 6);

    collapse_subtree(model_b_index);
    CHECK(rows() == 2);

    // 空白区全局展开/折叠作用于所有模型。
    expand_all();
    CHECK(rows() == 13);
    CHECK(is_expanded(row_of(model_a_index)));
    CHECK(is_expanded(row_of(model_b_index)));

    collapse_all();
    CHECK(rows() == 2);

    model.removeModel(model_a);
    model.removeModel(model_b);
    REQUIRE(waitForCondition([&] { return tree_model->rowCount() == 0; }));
    settle();
    CHECK(rows() == 0);
}

TEST_CASE("Actual undo clears offscreen selectors only after successful restoration", "[QML][undo]")
{
    application();
    QmlFixture f;
    auto* manager = f.manager;
    auto* app = f.app;
    auto* selection_state = f.selection_state;
    auto& model = *manager->getModelManager();
    auto& system = *manager->getFeatureSystemAdaptor()->featureSystem();
    systems::feature::HandlerMetaData meta;
    meta.name = "ManySelectors";
    REQUIRE(system.registerHandler(meta, systems::feature::FeatureSystem::SystemHandlerPtr { std::make_unique<ManySelectors>().release() }));
    auto* info = manager->getFeatureSystemAdaptor()->getFeaturesInfo().front();
    QJSValue active = f.engine.newObject();
    // 普通功能也使用统一入口身份；视口外参数仍由同一会话模型清理。
    active.setProperty("entryId", QStringLiteral("feature:ManySelectors:功能"));
    active.setProperty("isFeature", true);
    active.setProperty("info", f.engine.newQObject(info));
    app->setProperty("activeOperation", QVariant::fromValue(active));
    QSelection selection(std::make_unique<Selection>());
    selection.get()->ids = { 123 };
    selection.get()->type = ElementEnum::Face;
    for (int i = 0; i < 50; ++i)
        REQUIRE(manager->getFeatureSystemAdaptor()->setParameter("ManySelectors", i, QVariant::fromValue(&selection)));
    selection_state->setProperty("listeningSelectorIndex", 49);
    const auto revision = selection_state->property("selectionRevision").toInt();
    auto* undo = manager->getUndoStackAdaptor();
    int applied = 0;
    QObject::connect(undo, &QUndoStackAdaptor::applied, [&] { ++applied; });
    // 空历史和忙时拒绝都不得触发选择清理。
    undo->undo();
    CHECK(applied == 0);
    const Index mid = std::any_cast<Index>(system.invoke("ManySelectors"));
    REQUIRE(model.modelById(mid));
    REQUIRE(undo->canUndo());
    auto operation = model.beginWriteOperation(false);
    undo->undo();
    CHECK(applied == 0);
    CHECK(model.modelById(mid));
    CHECK(selection_state->property("listeningSelectorIndex").toInt() == 49);
    CHECK(selection_state->property("selectionRevision").toInt() == revision);
    for (int i = 0; i < 50; ++i)
        CHECK(*system.params("ManySelectors")->value(i).get<ArgTypeEnum::Selector>());
    operation.reset();
    undo->undo();
    CHECK(applied == 1);
    CHECK_FALSE(model.modelById(mid));
    CHECK(selection_state->property("listeningSelectorIndex").toInt() == -1);
    CHECK(selection_state->property("selectionRevision").toInt() > revision);
    for (int i = 0; i < 50; ++i)
        CHECK_FALSE(*system.params("ManySelectors")->value(i).get<ArgTypeEnum::Selector>());
    // redo 同样经真实恢复路径触发清理。
    REQUIRE(undo->canRedo());
    REQUIRE(manager->getFeatureSystemAdaptor()->setParameter("ManySelectors", 49, QVariant::fromValue(&selection)));
    selection_state->setProperty("listeningSelectorIndex", 49);
    undo->redo();
    CHECK(applied == 2);
    CHECK(model.modelById(mid));
    CHECK(selection_state->property("listeningSelectorIndex").toInt() == -1);
    CHECK_FALSE(*system.params("ManySelectors")->value(49).get<ArgTypeEnum::Selector>());
}
