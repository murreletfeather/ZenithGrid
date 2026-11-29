/** @file TestTreeModel.cpp
 * @brief 对象树增量行信号、类型身份与展开状态回归测试。
 */
#include "ComponentData.h"
#include "ComponentOperator.h"
#include "GeometryBuilder.h"
#include "GeometryData.h"
#include "MeshData.h"
#include "ModelLayer.h"
#include "ModelOperator.h"
#include "QModelQuery.h"
#include "SessionQuery.h"
#include "TreeModel.h"
#include "TreeModelTestHelpers.h"

#include <QCoreApplication>
#include <QPersistentModelIndex>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <memory>
#include <vtkCellType.h>

namespace {
QCoreApplication& application()
{
    static int argc = 1;
    static char name[] = "TestTreeModel";
    static char* argv[] = { name, nullptr };
    static QCoreApplication app(argc, argv);
    return app;
}

//! @brief 用有效三角面和四面体构造指定规模的对象树测试网格。
std::unique_ptr<MeshData> makeCountMesh(int face_count, int solid_count)
{
    auto mesh = std::make_unique<MeshData>();
    mesh->init();
    mesh->vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    mesh->vertex_count_ = 4;

    for (int face = 0; face < face_count; ++face) {
        mesh->face_vertices_.insert(mesh->face_vertices_.end(), { 0, 1, 2 });
        mesh->face_vertices_offset_.push_back(static_cast<Index>(mesh->face_vertices_.size()));
    }
    for (int solid = 0; solid < solid_count; ++solid) {
        mesh->solid_types_.push_back(VTK_TETRA);
        mesh->solid_vertices_.insert(mesh->solid_vertices_.end(), { 0, 1, 2, 3 });
        mesh->solid_vertices_offset_.push_back(static_cast<Index>(mesh->solid_vertices_.size()));
        mesh->solid_faces_offset_.push_back(0);
    }
    return mesh;
}

bool childVisible(const TreeModel& tree, const QModelIndex& parent, TreeNode::NodeType type)
{
    for (int i = 0; i < tree.rowCount(parent); ++i) {
        const QModelIndex child = tree.index(i, 0, parent);
        if (tree.data(child, TreeModel::NodeTypeRole).toInt() == static_cast<int>(type))
            return tree.data(child, TreeModel::IsVisibleRole).toBool();
    }
    return false;
}

//! @brief 构造带真实线性面连接表的网格，可选独立线用于父级三态回归。
std::unique_ptr<MeshData> makeTypedFaceMesh(std::initializer_list<int> point_counts, bool independent_edge = false)
{
    auto mesh = std::make_unique<MeshData>();
    mesh->vertex_positions_ = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 }, { -1, 0, 0 } };
    mesh->vertex_count_ = 5;
    mesh->face_vertices_offset_ = { 0 };
    for (int count : point_counts) {
        for (int id = 0; id < count; ++id)
            mesh->face_vertices_.push_back(id);
        mesh->face_vertices_offset_.push_back(static_cast<Index>(mesh->face_vertices_.size()));
    }
    if (independent_edge)
        mesh->edge_vertices_ = { 0, 1 };
    return mesh;
}

//! @brief 在同一维度组内按真实类型身份查找叶节点，避免依赖临时节点 ID 和行号。
QModelIndex findCellTypeIndex(const TreeModel& tree, const QModelIndex& group, int cell_type)
{
    for (int row = 0; row < tree.rowCount(group); ++row) {
        const auto index = tree.index(row, 0, group);
        const auto* node = static_cast<const TreeNode*>(index.internalPointer());
        if (node->nodeType == TreeNode::NodeType::CellType && node->cellType == cell_type)
            return index;
    }
    return { };
}
}

TEST_CASE("TreeModel applies structural changes through row signals", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    int resets = 0;
    int inserted = 0;
    int removed = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&tree, &QAbstractItemModel::rowsInserted, [&] { ++inserted; });
    QObject::connect(&tree, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });

    REQUIRE(tree.refresh());
    CHECK(resets == 0);
    CHECK(tree.rowCount() == 0);

    ComponentDatas components;
    auto mesh_component = std::make_unique<ComponentData>();
    mesh_component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(mesh_component));
    auto geometry_component = std::make_unique<ComponentData>();
    geometry_component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(geometry_component));

    const Index model_id = model.addModel("incremental", std::move(components));
    tree.refresh();
    CHECK(resets == 0);
    CHECK(inserted == 1);
    CHECK(removed == 0);
    REQUIRE(tree.rowCount() == 1);

    const QModelIndex model_index = tree.index(0, 0);
    REQUIRE(model_index.isValid());
    CHECK(tree.data(model_index, TreeModel::NameRole).toString() == "incremental");
    REQUIRE(tree.rowCount(model_index) == 2);

    const Index geometry_id = model.modelById(model_id)->componentIds()[1];
    const QModelIndex geometry_index = tree.findIndexByNodeId(geometry_id, 1);
    REQUIRE(geometry_index.isValid());
    CHECK(geometry_index.parent() == model_index);
    REQUIRE(tree.rowCount(geometry_index) == 1);
    CHECK(tree.data(tree.index(0, 0, geometry_index), TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::Geometry));

    const QPersistentModelIndex persistent_geometry(geometry_index);
    TreeNode* geometry_node = static_cast<TreeNode*>(geometry_index.internalPointer());

    ComponentDatas other_components;
    auto other_component = std::make_unique<ComponentData>();
    other_component->mesh = std::make_unique<MeshData>();
    other_components.push_back(std::move(other_component));
    const Index other_model_id = model.addModel("appended", std::move(other_components));
    tree.refresh();
    CHECK(resets == 0);
    CHECK(inserted == 2);
    REQUIRE(tree.rowCount() == 2);
    CHECK(persistent_geometry.isValid());
    CHECK(persistent_geometry.internalPointer() == geometry_node);
    CHECK(persistent_geometry.parent().internalPointer() == model_index.internalPointer());

    auto model_operator = model.getModelOperator(model_id);
    REQUIRE(model_operator);
    auto created_component = std::make_unique<ComponentData>();
    created_component->geometry = std::make_unique<GeometryData>();
    const Index created_id = model_operator->addGeometryComponent(std::move(created_component));

    tree.requestRefresh();
    CHECK_FALSE(tree.findIndexByNodeId(created_id, 1).isValid());
    REQUIRE(waitForCondition([&] { return tree.findIndexByNodeId(created_id, 1).isValid(); }));
    CHECK(resets == 0);
    REQUIRE(tree.rowCount(model_index) == 3);
    CHECK(tree.findIndexByNodeId(created_id, 1).isValid());

    model.removeComponent(created_id);
    tree.refresh();
    CHECK(resets == 0);
    CHECK(removed == 1);
    REQUIRE(tree.rowCount(model_index) == 2);
    CHECK_FALSE(tree.findIndexByNodeId(created_id, 1).isValid());

    model.removeModel(model_id);
    tree.refresh();
    CHECK(resets == 0);
    CHECK(removed == 2);
    REQUIRE(tree.rowCount() == 1);
    REQUIRE(tree.index(0, 0).isValid());
    CHECK(tree.data(tree.index(0, 0), TreeModel::NameRole).toString() == "appended");
    CHECK(tree.rowCount(tree.index(0, 0)) == 1);
}

TEST_CASE("TreeModel emits data changes for mutated component names", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    int data_changed = 0;
    QObject::connect(&tree, &QAbstractItemModel::dataChanged, [&] { ++data_changed; });

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("names", std::move(components));
    tree.refresh();

    const Index component_id = model.modelById(model_id)->componentIds().front();
    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());

    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->setName("renamed");
    tree.refresh();
    CHECK(data_changed > 0);
    CHECK(tree.data(component_index, TreeModel::NameRole).toString() == "renamed");
}


TEST_CASE("TreeModel reconciles changed models without rebuilding the tree", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    int resets = 0;
    int inserted = 0;
    int removed = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&tree, &QAbstractItemModel::rowsInserted, [&] { ++inserted; });
    QObject::connect(&tree, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });

    REQUIRE(tree.refresh());
    CHECK(resets == 0);

    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("reconcile", std::move(components));
    tree.refresh();
    const QModelIndex model_index = tree.index(0, 0);
    REQUIRE(tree.rowCount(model_index) == 1);

    auto model_operator = model.getModelOperator(model_id);
    REQUIRE(model_operator);
    auto appended = std::make_unique<ComponentData>();
    appended->geometry = std::make_unique<GeometryData>();
    const Index appended_id = model_operator->addGeometryComponent(std::move(appended));

    tree.refresh();
    CHECK(resets == 0);
    CHECK(inserted == 2);
    REQUIRE(tree.rowCount(model_index) == 2);
    CHECK(tree.findIndexByNodeId(appended_id, 1).isValid());

    const Index removed_id = model.modelById(model_id)->componentIds().front();
    model.removeComponent(removed_id);
    tree.refresh();
    CHECK(resets == 0);
    CHECK(removed == 1);
    REQUIRE(tree.rowCount(model_index) == 1);
    CHECK_FALSE(tree.findIndexByNodeId(removed_id, 1).isValid());
    CHECK(tree.findIndexByNodeId(appended_id, 1).isValid());
}

TEST_CASE("TreeModel removes mesh and geometry nodes incrementally", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    int resets = 0;
    int removed = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&tree, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("subnodes", std::move(components));
    tree.refresh();

    const Index component_id = model.modelById(model_id)->componentIds().front();
    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(tree.rowCount(component_index) == 2);

    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->removeMesh();
    model.flushNotifications();
    tree.refresh();
    CHECK(resets == 0);
    CHECK(removed == 1);
    REQUIRE(tree.rowCount(component_index) == 1);
    CHECK(tree.data(tree.index(0, 0, component_index), TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::Geometry));

    component_operator->removeGeometry();
    model.flushNotifications();
    tree.refresh();
    CHECK(resets == 0);
    CHECK(removed == 2);
    CHECK(tree.rowCount(component_index) == 0);
    CHECK(tree.findIndexByNodeId(component_id, 1).isValid());
    CHECK(tree.findIndexByNodeId(model_id, 0).isValid());
}

TEST_CASE("TreeModel shows a newly added subtype as visible", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("new subtype", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    tree.refresh();

    QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(tree.rowCount(component_index) == 1);

    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->replaceMesh(std::make_unique<MeshData>());
    model.flushNotifications();
    tree.refresh();

    component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(tree.rowCount(component_index) == 2);
    QModelIndex mesh_index;
    for (int i = 0; i < tree.rowCount(component_index); ++i) {
        const QModelIndex child = tree.index(i, 0, component_index);
        if (tree.data(child, TreeModel::NodeTypeRole).toInt()
            == static_cast<int>(TreeNode::NodeType::Mesh)) {
            mesh_index = child;
            break;
        }
    }
    REQUIRE(mesh_index.isValid());
    CHECK(tree.data(mesh_index, TreeModel::IsVisibleRole).toBool());
    CHECK(tree.data(component_index, TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("TreeModel keeps reported visibility when a subtype re-enters the tree", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("visibility restore", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    tree.refresh();

    const auto component_visible = [&] {
        return tree.data(tree.findIndexByNodeId(component_id, 1), TreeModel::IsVisibleRole).toBool();
    };
    const auto subtype_visible = [&](TreeNode::NodeType type) {
        return childVisible(tree, tree.findIndexByNodeId(component_id, 1), type);
    };

    // 瀹屾暣浜屽厓缁撴灉涓€娆″簲鐢細缃戞牸鍙銆佸嚑浣曢殣钘忋€?
    tree.syncComponentVisibility(component_id, true, false, { }, { });
    CHECK(subtype_visible(TreeNode::NodeType::Mesh));
    CHECK_FALSE(subtype_visible(TreeNode::NodeType::Geometry));
    CHECK(component_visible());

    // 鐪熷疄鍒犻櫎缃戞牸鍚庣粍浠跺彧鍓╅殣钘忕殑鍑犱綍锛屾覆鏌撳洖浼犻殢涔嬪彉涓?(false, false)銆?
    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->removeMesh();
    model.flushNotifications();
    tree.syncComponentVisibility(component_id, false, false, { }, { });
    tree.refresh();
    CHECK_FALSE(subtype_visible(TreeNode::NodeType::Mesh));
    CHECK_FALSE(component_visible());

    // 鎾ら攢鎭㈠锛氱粨鏋勫悓姝ュ皻鏈墽琛屾椂鍥炰紶"缃戞牸鍙銆佸嚑浣曢殣钘?锛屽垱寤哄悗涓嶅緱琚粯璁ゅ€艰鐩栥€?
    tree.syncComponentVisibility(component_id, true, false, { }, { });
    component_operator->replaceMesh(std::make_unique<MeshData>());
    model.flushNotifications();
    tree.refresh();

    CHECK(subtype_visible(TreeNode::NodeType::Mesh));
    CHECK_FALSE(subtype_visible(TreeNode::NodeType::Geometry));
    CHECK(component_visible());
}

TEST_CASE("TreeModel applies reported visibility to components waiting to enter the tree", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    components.push_back(std::make_unique<ComponentData>());
    const Index model_id = model.addModel("pending component", std::move(components));
    tree.refresh();

    auto model_operator = model.getModelOperator(model_id);
    REQUIRE(model_operator);
    auto created = std::make_unique<ComponentData>();
    created->geometry = std::make_unique<GeometryData>();
    created->mesh = makeTypedFaceMesh({ 3, 4 });
    const Index component_id = model_operator->addGeometryComponent(std::move(created));
    tree.requestRefresh();
    CHECK_FALSE(tree.findIndexByNodeId(component_id, 1).isValid());

    // 节点入树前回传网格开启、面类型全隐、几何关闭，构造节点不得丢失类型过滤。
    tree.syncComponentVisibility(component_id, true, false, { 5, 9 }, { });
    REQUIRE(waitForCondition([&] {
        const auto idx = tree.findIndexByNodeId(component_id, 1);
        return idx.isValid() && !tree.data(idx, TreeModel::IsVisibleRole).toBool();
    }));

    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    CHECK_FALSE(tree.data(component_index, TreeModel::IsVisibleRole).toBool());
    REQUIRE(tree.rowCount(component_index) == 2);
    const auto mesh_index = tree.index(0, 0, component_index);
    const auto faces = tree.index(0, 0, mesh_index);
    CHECK_FALSE(tree.data(mesh_index, TreeModel::IsVisibleRole).toBool());
    CHECK_FALSE(tree.data(findCellTypeIndex(tree, faces, 5), TreeModel::IsVisibleRole).toBool());
    CHECK_FALSE(tree.data(findCellTypeIndex(tree, faces, 9), TreeModel::IsVisibleRole).toBool());
    CHECK_FALSE(tree.data(tree.index(1, 0, component_index), TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("TreeModel requests visibility without mutating the display copy", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);
    REQUIRE(tree.refresh());

    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = makeCountMesh(1, 1);
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("request only", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    tree.refresh();

    int requests = 0;
    int requested_type = -1;
    int requested_object = -1;
    bool requested_visible = false;
    QObject::connect(&tree, &TreeModel::visibilityRequested, &tree,
        [&](int node_type, int object_id, bool visible) {
            ++requests;
            requested_type = node_type;
            requested_object = object_id;
            requested_visible = visible;
        });

    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    const QModelIndex mesh_index = tree.index(0, 0, component_index);
    REQUIRE(mesh_index.isValid());

    REQUIRE(tree.requestVisibility(mesh_index, false));
    CHECK(requests == 1);
    CHECK(requested_type == static_cast<int>(TreeNode::NodeType::Mesh));
    CHECK(requested_object == component_id);
    CHECK_FALSE(requested_visible);
    // 请求阶段不修改展示副本，必须等待 GUI 管线回传。
    CHECK(tree.data(component_index, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);
    CHECK(tree.data(mesh_index, TreeModel::VisibilityStateRole).toInt() == Qt::Checked);

    tree.syncComponentVisibility(component_id, true, false, { }, { });
    CHECK(tree.data(mesh_index, TreeModel::IsVisibleRole).toBool());
    CHECK(tree.data(component_index, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);

    tree.syncComponentVisibility(component_id, false, false, { }, { });
    CHECK_FALSE(tree.data(component_index, TreeModel::IsVisibleRole).toBool());
    requests = 0;
    tree.requestAllVisibility(true);
    CHECK(requests == 1); // 只对模型行发请求，由管线恢复整棵子树。
    CHECK_FALSE(tree.data(component_index, TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("TreeModel hides element nodes with their reported subtype", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = makeCountMesh(1, 1);
    component->geometry = std::make_unique<GeometryData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("element visibility", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    tree.refresh();

    tree.syncComponentVisibility(component_id, false, true, { }, { });
    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    REQUIRE(component_index.isValid());
    const QModelIndex mesh_index = tree.index(0, 0, component_index);
    REQUIRE(tree.data(mesh_index, TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::Mesh));
    CHECK_FALSE(tree.data(mesh_index, TreeModel::IsVisibleRole).toBool());
    REQUIRE(tree.rowCount(mesh_index) == 2);
    for (int i = 0; i < tree.rowCount(mesh_index); ++i)
        CHECK_FALSE(tree.data(tree.index(i, 0, mesh_index), TreeModel::IsVisibleRole).toBool());

    tree.syncComponentVisibility(component_id, true, true, { }, { });
    CHECK(tree.data(mesh_index, TreeModel::IsVisibleRole).toBool());
    for (int i = 0; i < tree.rowCount(mesh_index); ++i)
        CHECK(tree.data(tree.index(i, 0, mesh_index), TreeModel::IsVisibleRole).toBool());
    CHECK(tree.data(component_index, TreeModel::IsVisibleRole).toBool());
}

TEST_CASE("TreeModel keeps count child order and numbers", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto mesh_component = std::make_unique<ComponentData>();
    mesh_component->mesh = makeCountMesh(1, 1);
    // 面表中的空记录归入 2D 的“其他”，与三角形分别计数和控制。
    auto& offsets = mesh_component->mesh->face_vertices_offset_;
    offsets.push_back(offsets.back());
    components.push_back(std::move(mesh_component));
    auto geometry_component = std::make_unique<ComponentData>();
    geometry_component->geometry = std::make_unique<GeometryData>();
    geometry_component->geometry->setRootShape(
        GeometryBuilder::makeBox(0.0, 0.0, 0.0, 1.0, 2.0, 3.0));
    components.push_back(std::move(geometry_component));

    const Index model_id = model.addModel("count children", std::move(components));
    const auto component_ids = model.modelById(model_id)->componentIds();
    const Index mesh_component_id = component_ids[0];
    const Index geometry_component_id = component_ids[1];
    tree.refresh();

    auto child_of_type = [&tree](const QModelIndex& parent, TreeNode::NodeType type) {
        for (int i = 0; i < tree.rowCount(parent); ++i) {
            const QModelIndex child = tree.index(i, 0, parent);
            if (tree.data(child, TreeModel::NodeTypeRole).toInt() == static_cast<int>(type))
                return child;
        }
        return QModelIndex();
    };

    const QModelIndex mesh_component_index = tree.findIndexByNodeId(mesh_component_id, 1);
    const QModelIndex geometry_component_index = tree.findIndexByNodeId(geometry_component_id, 1);
    REQUIRE(mesh_component_index.isValid());
    REQUIRE(geometry_component_index.isValid());

    QModelIndex mesh_index = child_of_type(mesh_component_index, TreeNode::NodeType::Mesh);
    REQUIRE(mesh_index.isValid());
    CHECK(tree.data(mesh_index, TreeModel::NumberRole).toString() == "3");
    REQUIRE(tree.rowCount(mesh_index) == 2);
    const auto faces = tree.index(0, 0, mesh_index);
    CHECK(tree.data(faces, TreeModel::NodeTypeRole).toInt() == static_cast<int>(TreeNode::NodeType::D2));
    CHECK(tree.data(faces, TreeModel::NumberRole).toString() == "2");
    REQUIRE(tree.rowCount(faces) == 2);
    const auto other = findCellTypeIndex(tree, faces, VTK_EMPTY_CELL);
    REQUIRE(other.isValid());
    CHECK(tree.data(other, TreeModel::NameRole).toString() == QStringLiteral("其他"));
    CHECK(tree.data(other, TreeModel::NumberRole).toInt() == 1);
    tree.syncComponentVisibility(mesh_component_id, true, false, { VTK_EMPTY_CELL }, { });
    CHECK_FALSE(tree.data(other, TreeModel::IsVisibleRole).toBool());
    CHECK(tree.data(findCellTypeIndex(tree, faces, VTK_TRIANGLE), TreeModel::IsVisibleRole).toBool());
    CHECK(tree.data(tree.index(1, 0, mesh_index), TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::D3));
    CHECK(tree.data(tree.index(1, 0, mesh_index), TreeModel::NumberRole).toString() == "1");

    QModelIndex geometry_index = child_of_type(
        geometry_component_index, TreeNode::NodeType::Geometry);
    REQUIRE(geometry_index.isValid());
    CHECK(tree.data(geometry_index, TreeModel::NumberRole).toString() == "27");
    REQUIRE(tree.rowCount(geometry_index) == 4);
    const TreeNode::NodeType geometry_types[] = {
        TreeNode::NodeType::Vertex,
        TreeNode::NodeType::Edge,
        TreeNode::NodeType::Face,
        TreeNode::NodeType::Solid,
    };
    const char* geometry_numbers[] = { "8", "12", "6", "1" };
    for (int i = 0; i < 4; ++i) {
        const QModelIndex child = tree.index(i, 0, geometry_index);
        CHECK(tree.data(child, TreeModel::NodeTypeRole).toInt()
            == static_cast<int>(geometry_types[i]));
        CHECK(tree.data(child, TreeModel::NumberRole).toString() == geometry_numbers[i]);
    }

    int resets = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });
    auto component_operator = model.getComponentOperator(mesh_component_id);
    REQUIRE(component_operator);
    component_operator->replaceMesh(makeCountMesh(1, 0));
    model.flushNotifications();
    tree.invalidateMeshCellTypeCounts(mesh_component_id);
    tree.refresh();

    mesh_index = child_of_type(mesh_component_index, TreeNode::NodeType::Mesh);
    REQUIRE(mesh_index.isValid());
    CHECK(tree.data(mesh_index, TreeModel::NumberRole).toString() == "1");
    REQUIRE(tree.rowCount(mesh_index) == 1);
    CHECK(tree.data(tree.index(0, 0, mesh_index), TreeModel::NodeTypeRole).toInt()
        == static_cast<int>(TreeNode::NodeType::D2));
    CHECK(tree.data(tree.index(0, 0, mesh_index), TreeModel::NumberRole).toString() == "1");

    component_operator->replaceMesh(makeCountMesh(0, 0));
    model.flushNotifications();
    tree.invalidateMeshCellTypeCounts(mesh_component_id);
    tree.refresh();

    mesh_index = child_of_type(mesh_component_index, TreeNode::NodeType::Mesh);
    REQUIRE(mesh_index.isValid());
    CHECK(tree.data(mesh_index, TreeModel::NumberRole).toString() == "0");
    CHECK(tree.rowCount(mesh_index) == 0);
    CHECK(resets == 0);
}

TEST_CASE("TreeModel resets state when the model query changes", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("query lifecycle", std::move(components));
    tree.refresh();
    REQUIRE(tree.rowCount() == 1);

    ModelLayer other_model;
    session::SessionQuery other_query(other_model);
    QModelQuery other_model_query(&other_query);
    ComponentDatas other_components;
    auto other_component = std::make_unique<ComponentData>();
    other_component->mesh = std::make_unique<MeshData>();
    other_components.push_back(std::move(other_component));
    other_model.addModel("replacement query", std::move(other_components));

    tree.setModelQuery(&other_model_query);
    REQUIRE(tree.rowCount() == 1);
    CHECK(tree.data(tree.index(0, 0), TreeModel::NameRole).toString() == "replacement query");

    REQUIRE_NOTHROW(tree.setModelQuery(nullptr));
    CHECK(tree.rowCount() == 0);
    REQUIRE_NOTHROW(tree.refresh());

    tree.setModelQuery(&model_query);
    REQUIRE(tree.refresh());
    REQUIRE(tree.rowCount() == 1);
    CHECK(tree.data(tree.index(0, 0), TreeModel::NameRole).toString() == "query lifecycle");
}

TEST_CASE("TreeModel resets fake node ids on full rebuild", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("fake ids", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    tree.refresh();

    auto mesh_node_id = [&]() {
        const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
        REQUIRE(component_index.isValid());
        REQUIRE(tree.rowCount(component_index) == 1);
        const QModelIndex mesh_index = tree.index(0, 0, component_index);
        REQUIRE(tree.data(mesh_index, TreeModel::NodeTypeRole).toInt()
            == static_cast<int>(TreeNode::NodeType::Mesh));
        return tree.data(mesh_index, TreeModel::NodeIdRole).toInt();
    };

    const int first_fake_id = mesh_node_id();
    REQUIRE(first_fake_id < 0);

    tree.setModelQuery(nullptr);
    tree.setModelQuery(&model_query);
    REQUIRE(tree.refresh());
    CHECK(mesh_node_id() == first_fake_id);
}

TEST_CASE("TreeModel consumes changes queued during a flush on the next timer", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    for (int i = 0; i < 3; ++i) {
        auto component = std::make_unique<ComponentData>();
        component->mesh = std::make_unique<MeshData>();
        components.push_back(std::move(component));
    }
    const Index model_id = model.addModel("flush reentrancy", std::move(components));
    const auto component_ids = model.modelById(model_id)->componentIds();
    const Index first_id = component_ids[0];
    const Index second_id = component_ids[1];
    const Index third_id = component_ids[2];
    tree.refresh();

    auto first_operator = model.getComponentOperator(first_id);
    auto second_operator = model.getComponentOperator(second_id);
    auto third_operator = model.getComponentOperator(third_id);
    REQUIRE(first_operator);
    REQUIRE(second_operator);
    REQUIRE(third_operator);
    first_operator->setName("first-updated");
    second_operator->setName("second-updated");
    model.flushNotifications();

    bool queued_second = false;
    QObject::connect(&tree, &QAbstractItemModel::dataChanged, [&] {
        if (!queued_second) {
            queued_second = true;
            third_operator->setName("third-updated");
            tree.requestRefresh();
        }
    });

    tree.requestRefresh();
    REQUIRE(waitForCondition([&] {
        return tree.data(tree.findIndexByNodeId(first_id, 1), TreeModel::NameRole).toString() == "first-updated"
            && tree.data(tree.findIndexByNodeId(second_id, 1), TreeModel::NameRole).toString() == "second-updated"
            && tree.data(tree.findIndexByNodeId(third_id, 1), TreeModel::NameRole).toString() == "third-updated";
    }));
    CHECK(queued_second);
}

TEST_CASE("TreeModel coalesces data changes and inserts components on flush", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    REQUIRE(tree.refresh());
    ComponentDatas components;
    for (int i = 0; i < 2; ++i) {
        auto component = std::make_unique<ComponentData>();
        component->mesh = std::make_unique<MeshData>();
        components.push_back(std::move(component));
    }
    const Index model_id = model.addModel("coalesce", std::move(components));
    tree.refresh();

    const auto component_ids = model.modelById(model_id)->componentIds();
    const Index component_id = component_ids[0];
    const Index second_component_id = component_ids[1];
    const QModelIndex component_index = tree.findIndexByNodeId(component_id, 1);
    const QModelIndex second_component_index = tree.findIndexByNodeId(second_component_id, 1);
    REQUIRE(component_index.isValid());
    REQUIRE(second_component_index.isValid());

    int data_changed = 0;
    int inserted = 0;
    int removed = 0;
    int resets = 0;
    QObject::connect(&tree, &QAbstractItemModel::dataChanged, [&] { ++data_changed; });
    QObject::connect(&tree, &QAbstractItemModel::rowsInserted, [&] { ++inserted; });
    QObject::connect(&tree, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });

    auto component_operator = model.getComponentOperator(component_id);
    auto second_component_operator = model.getComponentOperator(second_component_id);
    REQUIRE(component_operator);
    REQUIRE(second_component_operator);
    component_operator->setName("renamed");
    second_component_operator->setName("renamed-second");
    tree.requestRefresh();
    tree.requestRefresh();
    tree.requestRefresh();
    tree.requestRefresh();
    CHECK(data_changed == 0);

    REQUIRE(waitForCondition([&] {
        return tree.data(component_index, TreeModel::NameRole).toString() == "renamed"
            && tree.data(second_component_index, TreeModel::NameRole).toString() == "renamed-second";
    }));
    CHECK(data_changed == 2);
    CHECK(inserted == 0);
    CHECK(removed == 0);
    CHECK(resets == 0);

    auto model_operator = model.getModelOperator(model_id);
    REQUIRE(model_operator);
    auto created = std::make_unique<ComponentData>();
    created->geometry = std::make_unique<GeometryData>();
    const Index created_id = model_operator->addGeometryComponent(std::move(created));
    CHECK_FALSE(tree.findIndexByNodeId(created_id, 1).isValid());
    tree.requestRefresh();
    CHECK_FALSE(tree.findIndexByNodeId(created_id, 1).isValid());
    REQUIRE(waitForCondition([&] { return tree.findIndexByNodeId(created_id, 1).isValid(); }));
    CHECK(inserted == 1);
    CHECK(resets == 0);
}

TEST_CASE("TreeModel batches structural refresh requests", "[TreeModel]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);

    int resets = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, [&] { ++resets; });

    ComponentDatas components;
    auto component = std::make_unique<ComponentData>();
    component->mesh = std::make_unique<MeshData>();
    components.push_back(std::move(component));
    const Index model_id = model.addModel("batched structure", std::move(components));

    tree.requestRefresh();
    CHECK(tree.rowCount() == 0);
    REQUIRE(waitForCondition([&] { return tree.rowCount() == 1; }));
    CHECK(resets == 0);

    model.removeModel(model_id);
    tree.requestRefresh();
    CHECK(tree.rowCount() == 1);
    REQUIRE(waitForCondition([&] { return tree.rowCount() == 0; }));
    CHECK(resets == 0);
}

TEST_CASE("TreeModel reconciles cell types without replacing retained nodes", "[TreeModel][mesh-types]")
{
    application();
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    auto component = std::make_unique<ComponentData>();
    component->mesh = makeTypedFaceMesh({ 3, 4 });
    ComponentDatas components;
    components.push_back(std::move(component));
    const Index model_id = model.addModel("typed faces", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();
    TreeModel tree;
    tree.setModelQuery(&model_query);
    const auto component_index = tree.findIndexByNodeId(component_id, 1);
    const auto mesh_index = tree.index(0, 0, component_index);
    const auto faces = tree.index(0, 0, mesh_index);
    REQUIRE(tree.rowCount(faces) == 2);
    const QPersistentModelIndex triangle(findCellTypeIndex(tree, faces, 5));
    const QPersistentModelIndex quad(findCellTypeIndex(tree, faces, 9));
    REQUIRE(triangle.isValid());
    REQUIRE(quad.isValid());
    const auto* triangle_node = triangle.internalPointer();
    const auto* quad_node = quad.internalPointer();
    int resets = 0, inserted = 0, removed = 0;
    QObject::connect(&tree, &QAbstractItemModel::modelReset, &tree, [&] { ++resets; });
    QObject::connect(&tree, &QAbstractItemModel::rowsInserted, &tree,
        [&](const QModelIndex& parent, int first, int last) {
            if (parent == faces)
                inserted += last - first + 1;
        });
    QObject::connect(&tree, &QAbstractItemModel::rowsRemoved, &tree,
        [&](const QModelIndex& parent, int first, int last) {
            if (parent == faces)
                removed += last - first + 1;
        });
    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    const auto replace_and_request = [&](std::initializer_list<int> point_counts) {
        component_operator->replaceMesh(makeTypedFaceMesh(point_counts));
        model.flushNotifications();
        tree.invalidateMeshCellTypeCounts(component_id);
        tree.requestRefresh();
    };

    // 数量变化只更新原叶节点，不影响其索引、身份或兄弟节点。
    replace_and_request({ 3, 3, 4 });
    CHECK(tree.data(triangle, TreeModel::NumberRole).toInt() == 1);
    REQUIRE(waitForCondition([&] { return tree.data(triangle, TreeModel::NumberRole).toInt() == 2; }));
    CHECK(triangle.internalPointer() == triangle_node);
    CHECK(quad.internalPointer() == quad_node);
    CHECK(inserted == 0);
    CHECK(removed == 0);

    // 总面数不变而四边形被多边形替换，必须按类型身份对账，不能复用同一 NodeType 的叶。
    replace_and_request({ 3, 5, 5 });
    REQUIRE(waitForCondition([&] {
        return !quad.isValid() && findCellTypeIndex(tree, faces, 7).isValid();
    }));
    CHECK(triangle.isValid());
    CHECK(triangle.internalPointer() == triangle_node);
    CHECK(tree.data(mesh_index, TreeModel::NumberRole).toInt() == 3);
    const QPersistentModelIndex polygon(findCellTypeIndex(tree, faces, 7));
    const auto* polygon_node = polygon.internalPointer();
    CHECK(tree.data(polygon, TreeModel::NumberRole).toInt() == 2);
    CHECK(inserted == 1);
    CHECK(removed == 1);

    // 只移除消失的类型，保留多边形节点及其随行移动的持久索引。
    replace_and_request({ 5, 5 });
    REQUIRE(waitForCondition([&] { return !triangle.isValid() && tree.rowCount(faces) == 1; }));
    CHECK(polygon.isValid());
    CHECK(polygon.internalPointer() == polygon_node);
    CHECK(polygon.row() == 0);
    CHECK(tree.data(mesh_index, TreeModel::NumberRole).toInt() == 2);
    CHECK(inserted == 1);
    CHECK(removed == 2);
    CHECK(resets == 0);
}

TEST_CASE("TreeModel updates ancestor tri-state after removing the visible cell type", "[TreeModel][mesh-types]")
{
    application();
    bool independent_edge = false;
    SECTION("face cells only") { }
    SECTION("an independent line stays visible")
    {
        independent_edge = true;
    }
    ModelLayer model;
    session::SessionQuery query(model);
    QModelQuery model_query(&query);
    TreeModel tree;
    tree.setModelQuery(&model_query);
    auto component = std::make_unique<ComponentData>();
    component->mesh = makeTypedFaceMesh({ 3, 4 }, independent_edge);
    ComponentDatas components;
    components.push_back(std::move(component));
    const Index model_id = model.addModel("type visibility", std::move(components));
    const Index component_id = model.modelById(model_id)->componentIds().front();

    tree.requestRefresh();
    REQUIRE(waitForCondition([&] { return tree.findIndexByNodeId(component_id, 1).isValid(); }));
    tree.syncComponentVisibility(component_id, true, false, { 9 }, { });
    const auto component_index = tree.findIndexByNodeId(component_id, 1);
    const auto mesh_index = tree.index(0, 0, component_index);
    const auto faces = tree.index(independent_edge ? 1 : 0, 0, mesh_index);
    REQUIRE(tree.rowCount(faces) == 2);
    CHECK(tree.data(findCellTypeIndex(tree, faces, 5), TreeModel::IsVisibleRole).toBool());
    CHECK_FALSE(tree.data(findCellTypeIndex(tree, faces, 9), TreeModel::IsVisibleRole).toBool());
    const std::array ancestors { faces, mesh_index, component_index };
    std::array<bool, 3> notified { };
    for (const auto& index : ancestors)
        CHECK(tree.data(index, TreeModel::VisibilityStateRole).toInt() == Qt::PartiallyChecked);
    QObject::connect(&tree, &QAbstractItemModel::dataChanged, &tree,
        [&](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
            if (!roles.contains(TreeModel::VisibilityStateRole))
                return;
            for (std::size_t i = 0; i < ancestors.size(); ++i) {
                const auto& index = ancestors[i];
                if (first.parent() == index.parent() && first.row() <= index.row() && index.row() <= last.row())
                    notified[i] = true;
            }
        });

    // 总开关未变，删除唯一可见类型后仍必须通知父级状态；独立线不受面类型过滤影响。
    auto component_operator = model.getComponentOperator(component_id);
    REQUIRE(component_operator);
    component_operator->replaceMesh(makeTypedFaceMesh({ 4 }, independent_edge));
    model.flushNotifications();
    tree.invalidateMeshCellTypeCounts(component_id);
    tree.requestRefresh();
    REQUIRE(waitForCondition([&] {
        return tree.rowCount(faces) == 1 && !findCellTypeIndex(tree, faces, 5).isValid();
    }));
    CHECK(tree.data(faces, TreeModel::VisibilityStateRole).toInt() == Qt::Unchecked);
    const int expected_state = independent_edge ? Qt::PartiallyChecked : Qt::Unchecked;
    CHECK(tree.data(mesh_index, TreeModel::VisibilityStateRole).toInt() == expected_state);
    CHECK(tree.data(component_index, TreeModel::VisibilityStateRole).toInt() == expected_state);
    CHECK(notified[0]);
    if (!independent_edge) {
        CHECK(notified[1]);
        CHECK(notified[2]);
    }
}
