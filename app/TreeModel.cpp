#include "TreeModel.h"
#include "QModelQuery.h"

#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <array>
#include <functional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
/** @brief 把原始 VTK 单元类型号转换为展示名称，未知类型仍保留独立入口。 */
QString cellTypeName(int dimension, int type)
{
    if (dimension == 2 && type == 0)
        return TreeModel::tr("其他");
    switch (type) {
    case 5:
        return TreeModel::tr("三角形");
    case 9:
        return TreeModel::tr("四边形");
    case 7:
        return TreeModel::tr("多边形");
    case 10:
        return TreeModel::tr("四面体");
    case 11:
        return TreeModel::tr("体素");
    case 12:
        return TreeModel::tr("六面体");
    case 13:
        return TreeModel::tr("三棱柱");
    case 14:
        return TreeModel::tr("金字塔");
    case 15:
        return TreeModel::tr("五棱柱");
    case 16:
        return TreeModel::tr("六棱柱");
    case 42:
        return TreeModel::tr("多面体");
    default:
        return TreeModel::tr("单元类型 %1").arg(type);
    }
}

TreeNode* findChildOfType(TreeNode* parent, TreeNode::NodeType type)
{
    if (!parent)
        return nullptr;
    for (TreeNode* child : parent->children) {
        if (child->nodeType == type)
            return child;
    }
    return nullptr;
}

/** @brief 从节点类别读取网格维度，具体单元类型沿用父节点的维度。 */
int meshDimension(const TreeNode& node)
{
    const auto type = node.nodeType == TreeNode::NodeType::CellType ? node.parent->nodeType : node.nodeType;
    switch (type) {
    case TreeNode::NodeType::D1:
        return 1;
    case TreeNode::NodeType::D2:
        return 2;
    case TreeNode::NodeType::D3:
        return 3;
    default:
        return 0;
    }
}

struct ChildTypeName {
    TreeNode::NodeType type;
    const char* name;
};

constexpr ChildTypeName kMeshChildren[] = {
    { TreeNode::NodeType::D1, "1D（独立边）" },
    { TreeNode::NodeType::D2, "2D" },
    { TreeNode::NodeType::D3, "3D" },
};

constexpr ChildTypeName kGeometryChildren[] = {
    { TreeNode::NodeType::Vertex, "Vertex" },
    { TreeNode::NodeType::Edge, "Edge" },
    { TreeNode::NodeType::Face, "Face" },
    { TreeNode::NodeType::Solid, "Solid" },
};
}

TreeModel::TreeModel(QObject* parent)
    : QAbstractItemModel(parent)
{
    rootNode = new TreeNode("root");
    rootNode->nodeId = -1;

    refresh_timer_ = new QTimer(this);
    refresh_timer_->setSingleShot(true);
    refresh_timer_->setInterval(50);
    connect(refresh_timer_, &QTimer::timeout, this, &TreeModel::flushPendingRefresh);
}

TreeModel::~TreeModel()
{
    delete rootNode;
}

QModelIndex TreeModel::index(int row, int column, const QModelIndex& parent) const
{
    if (!hasIndex(row, column, parent))
        return QModelIndex();

    TreeNode* parentNode = getNode(parent);

    if (row < 0 || row >= parentNode->children.size())
        return QModelIndex();

    return createIndex(row, column, parentNode->children[row]);
}

QModelIndex TreeModel::parent(const QModelIndex& child) const
{
    if (!child.isValid())
        return QModelIndex();

    TreeNode* childNode = static_cast<TreeNode*>(child.internalPointer());
    TreeNode* parentNode = childNode->parent;

    if (!parentNode || parentNode == rootNode)
        return QModelIndex();

    TreeNode* grandParent = parentNode->parent;
    int row = grandParent->children.indexOf(parentNode);
    return createIndex(row, 0, parentNode);
}

int TreeModel::rowCount(const QModelIndex& parent) const
{
    TreeNode* parentNode = getNode(parent);
    return parentNode->children.size();
}

int TreeModel::columnCount(const QModelIndex&) const
{
    return 1;
}

QVariant TreeModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid())
        return QVariant();

    TreeNode* node = static_cast<TreeNode*>(index.internalPointer());

    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return node->name;

    case NumberRole:
        return node->number;

    case NodeIdRole:
        return node->nodeId;

    case IsVisibleRole:
        return visibilityState(node) != Qt::Unchecked;
    case VisibilityStateRole:
        return visibilityState(node);
    case CanToggleVisibilityRole:
        return node->nodeType == TreeNode::NodeType::Model
            || node->nodeType == TreeNode::NodeType::Component
            || node->nodeType == TreeNode::NodeType::Mesh
            || node->nodeType == TreeNode::NodeType::Geometry || meshDimension(*node) > 0;

    case ComponentIdRole: {
        TreeNode* cur = node;
        while (cur && cur->parent && cur->parent != rootNode) {
            if (cur->parent->parent == rootNode)
                return cur->nodeId;
            cur = cur->parent;
        }
        return -1;
    }

    case NodeTypeRole:
        return static_cast<int>(node->nodeType);

    default:
        return QVariant();
    }
}

QHash<int, QByteArray> TreeModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles[NameRole]     = "name";
    roles[NumberRole]   = "number";
    roles[NodeIdRole]   = "nodeId";
    roles[IsVisibleRole] = "isVisible";
    roles[ComponentIdRole] = "componentId";
    roles[NodeTypeRole] = "nodeType";
    roles[VisibilityStateRole] = "visibilityState";
    roles[CanToggleVisibilityRole] = "canToggleVisibility";
    return roles;
}

TreeNode* TreeModel::getNode(const QModelIndex& index) const
{
    if (index.isValid())
        return static_cast<TreeNode*>(index.internalPointer());
    return rootNode;
}

bool TreeModel::refresh()
{
    if (!modelQuery_)
        return false;

    if (refresh_timer_->isActive())
        refresh_timer_->stop();
    refresh_pending_ = false;

    refreshing_ = true;
    reconcileAllFromQuery();
    refreshing_ = false;

    // 对账期间收到的新通知留到下一轮定时器消费。
    if (refresh_pending_ && !refresh_timer_->isActive())
        refresh_timer_->start();
    return true;
}

void TreeModel::requestRefresh()
{
    if (!modelQuery_)
        return;

    refresh_pending_ = true;
    if (!refreshing_ && !refresh_timer_->isActive())
        refresh_timer_->start();
}

int TreeModel::meshChildCount(const MeshNodeInfo& info, TreeNode::NodeType type)
{
    switch (type) {
    case TreeNode::NodeType::D1:
        return info.edge_count;
    case TreeNode::NodeType::D2:
        return info.face_count;
    case TreeNode::NodeType::D3:
        return info.solid_count;
    default:
        Q_ASSERT(false);
        return 0;
    }
}

int TreeModel::geometryChildCount(const GeometryNodeInfo& info, TreeNode::NodeType type)
{
    switch (type) {
    case TreeNode::NodeType::Vertex:
        return info.vertex_count;
    case TreeNode::NodeType::Edge:
        return info.edge_count;
    case TreeNode::NodeType::Face:
        return info.face_count;
    case TreeNode::NodeType::Solid:
        return info.solid_count;
    default:
        Q_ASSERT(false);
        return 0;
    }
}

void TreeModel::fillComponentData(ComponentNodeInfo& info)
{
    if (info.has_mesh) {
        const QVariantMap mesh = modelQuery_->getMeshSummary(info.id);
        info.mesh.edge_count = mesh["edge_count"].toInt();
        info.mesh.face_count = mesh["face_count"].toInt();
        info.mesh.solid_count = mesh["solid_count"].toInt();
        // 普通摘要不扫描单元；详细类型统计只在对应缓存失效后重新查询。
        if (!mesh_cell_type_counts_.contains(info.id))
            mesh_cell_type_counts_[info.id] = modelQuery_->getMeshCellTypeCounts(info.id);
        info.mesh.cell_types = mesh_cell_type_counts_.at(info.id);
    }
    if (info.has_geometry) {
        const QVariantMap geometry = modelQuery_->getGeometrySummary(info.id);
        info.geometry.vertex_count = geometry["vertex_count"].toInt();
        info.geometry.edge_count = geometry["edge_count"].toInt();
        info.geometry.face_count = geometry["face_count"].toInt();
        info.geometry.solid_count = geometry["solid_count"].toInt();
    }
}

TreeModel::ModelNodeInfo TreeModel::queryModel(Index model_id)
{
    ModelNodeInfo info;
    info.id = model_id;
    info.name = modelQuery_->getModelName(model_id);
    const QVariantList components = modelQuery_->getComponentsSummary(model_id);
    info.component_count = components.size();
    info.components.reserve(components.size());
    for (const QVariant& value : components) {
        const QVariantMap component = value.toMap();
        ComponentNodeInfo component_info;
        component_info.id = component["component_id"].toInt();
        component_info.name = component["name"].toString();
        component_info.has_mesh = component["has_mesh"].toBool();
        component_info.has_geometry = component["has_geometry"].toBool();
        fillComponentData(component_info);
        info.components.push_back(std::move(component_info));
    }
    return info;
}

TreeNode* TreeModel::buildMeshNode(const MeshNodeInfo& info)
{
    auto* node = new TreeNode("Mesh", QString::number(info.edge_count + info.face_count + info.solid_count));
    node->nodeId = next_fake_id_--;
    node->nodeType = TreeNode::NodeType::Mesh;

    for (const ChildTypeName& spec : kMeshChildren) {
        const int count = meshChildCount(info, spec.type);
        if (count <= 0)
            continue;
        auto* child = new TreeNode(spec.name, QString::number(count), node);
        child->nodeId = next_fake_id_--;
        child->nodeType = spec.type;
        const int dimension = meshDimension(*child);
        if (dimension == 1)
            continue;
        // 尚未挂入模型的子树直接构造，整棵子树插入前统一应用已回传的过滤状态。
        const auto& types = dimension == 2 ? info.cell_types.face_type_counts : info.cell_types.solid_type_counts;
        for (const auto& [type, count] : types) {
            auto* leaf = new TreeNode(cellTypeName(dimension, type), QString::number(count), child);
            leaf->nodeId = next_fake_id_--;
            leaf->nodeType = TreeNode::NodeType::CellType;
            leaf->cellType = type;
        }
    }
    return node;
}

TreeNode* TreeModel::buildGeometryNode(const GeometryNodeInfo& info)
{
    auto* node = new TreeNode("Geometry",
        QString::number(info.vertex_count + info.edge_count + info.face_count + info.solid_count));
    node->nodeId = next_fake_id_--;
    node->nodeType = TreeNode::NodeType::Geometry;

    for (const ChildTypeName& spec : kGeometryChildren) {
        const int count = geometryChildCount(info, spec.type);
        if (count <= 0)
            continue;
        auto* child = new TreeNode(spec.name, QString::number(count), node);
        child->nodeId = next_fake_id_--;
        child->nodeType = spec.type;
    }
    return node;
}

TreeNode* TreeModel::buildComponentNode(const ComponentNodeInfo& info)
{
    auto* node = new TreeNode(info.name);
    node->nodeId = info.id;
    node->nodeType = TreeNode::NodeType::Component;

    if (info.has_mesh) {
        TreeNode* mesh = buildMeshNode(info.mesh);
        mesh->parent = node;
        node->children.push_back(mesh);
    }
    if (info.has_geometry) {
        TreeNode* geometry = buildGeometryNode(info.geometry);
        geometry->parent = node;
        node->children.push_back(geometry);
    }

    syncSubNodes(node, false);
    return node;
}

TreeNode* TreeModel::buildModelNode(const ModelNodeInfo& info)
{
    auto* node = new TreeNode(info.name, QString::number(info.component_count));
    node->nodeId = info.id;
    node->nodeType = TreeNode::NodeType::Model;

    for (const ComponentNodeInfo& component_info : info.components) {
        TreeNode* component = buildComponentNode(component_info);
        component->parent = node;
        node->children.push_back(component);
    }

    bool any_visible = false;
    for (TreeNode* child : node->children) {
        if (child->isVisible) {
            any_visible = true;
            break;
        }
    }
    node->isVisible = any_visible || node->children.isEmpty();
    return node;
}

const TreeModel::SubVisibility& TreeModel::subVisibility(Index component_id) const
{
    static const SubVisibility default_visibility;
    const auto it = sub_visibility_.find(component_id);
    return it == sub_visibility_.end() ? default_visibility : it->second;
}

bool TreeModel::syncSubNodes(TreeNode* node, bool notify)
{
    if (!node)
        return false;

    const int old_state = visibilityState(node);
    Index component_id = -1;
    for (TreeNode* current = node; current && current != rootNode; current = current->parent) {
        if (current->nodeType == TreeNode::NodeType::Component) {
            component_id = current->nodeId;
            break;
        }
    }
    const auto& sub = subVisibility(component_id);
    bool changed = false;
    for (TreeNode* child : node->children) {
        bool visible = node->isVisible;
        if (child->nodeType == TreeNode::NodeType::Mesh)
            visible = sub.mesh;
        else if (child->nodeType == TreeNode::NodeType::Geometry)
            visible = sub.geometry;
        if (child->isVisible != visible) {
            child->isVisible = visible;
            if (notify)
                notifyNodeData(child, { IsVisibleRole, VisibilityStateRole });
            changed = true;
        }
        changed = syncSubNodes(child, notify) || changed;
    }

    // 空组件直接使用管线回传的总开关；有内容时由子节点派生。
    if (node->nodeType == TreeNode::NodeType::Component) {
        bool any_visible = false;
        for (TreeNode* child : node->children)
            any_visible = any_visible || child->isVisible;
        node->isVisible = node->children.isEmpty() ? (sub.mesh || sub.geometry) : any_visible;
    }

    // 布尔显隐可能不变而三态变化，父行也必须刷新。
    if (visibilityState(node) != old_state) {
        if (notify)
            notifyNodeData(node, { IsVisibleRole, VisibilityStateRole });
        changed = true;
    }
    return changed;
}

int TreeModel::visibilityState(const TreeNode* node) const
{
    if (!node)
        return Qt::Unchecked;
    if (node->children.isEmpty()) {
        if (!node->isVisible)
            return Qt::Unchecked;
        if (const int dimension = meshDimension(*node); dimension > 0) {
            const auto* component = node->parent;
            while (component && component->nodeType != TreeNode::NodeType::Component)
                component = component->parent;
            if (component) {
                const auto counts = subVisibility(component->nodeId).hidden_counts.value(dimension - 1).toMap();
                const auto hidden = counts.value(QString::number(node->cellType)).toInt();
                if (hidden > 0)
                    return hidden >= node->number.toInt() ? Qt::Unchecked : Qt::PartiallyChecked;
            }
        }
        return Qt::Checked;
    }

    bool any_visible = false;
    bool all_visible = true;
    for (const TreeNode* child : node->children) {
        const int state = visibilityState(child);
        any_visible = any_visible || state != Qt::Unchecked;
        all_visible = all_visible && state == Qt::Checked;
    }
    return all_visible ? Qt::Checked : any_visible ? Qt::PartiallyChecked
                                                   : Qt::Unchecked;
}

void TreeModel::notifyAncestors(TreeNode* node)
{
    for (TreeNode* current = node ? node->parent : nullptr; current && current != rootNode; current = current->parent) {
        const QModelIndex index = indexOfNode(current);
        if (index.isValid())
            emit dataChanged(index, index, { IsVisibleRole, VisibilityStateRole });
    }
}

void TreeModel::pruneStaleVisibility()
{
    for (auto it = sub_visibility_.begin(); it != sub_visibility_.end();) {
        if (!modelQuery_->hasComponent(it->first))
            it = sub_visibility_.erase(it);
        else
            ++it;
    }
    // 组件彻底离开查询后再清理，不能丢弃尚未入树的完整管线回传。
    std::erase_if(mesh_cell_type_counts_, [this](const auto& entry) { return !modelQuery_->hasComponent(entry.first); });
}

void TreeModel::rebuildComponentLookup()
{
    component_lookup_.clear();
    for (TreeNode* model : rootNode->children) {
        for (TreeNode* component : model->children) {
            if (component->nodeType == TreeNode::NodeType::Component)
                component_lookup_[component->nodeId] = component;
        }
    }
}

QModelIndex TreeModel::indexOfNode(TreeNode* node) const
{
    if (!node || node == rootNode || !node->parent)
        return QModelIndex();

    const int row = node->parent->children.indexOf(node);
    if (row < 0)
        return QModelIndex();
    return createIndex(row, 0, node);
}

void TreeModel::notifyNodeData(TreeNode* node, const QVector<int>& roles)
{
    const QModelIndex index = indexOfNode(node);
    if (index.isValid())
        emit dataChanged(index, index, roles);
}

void TreeModel::insertChildNode(TreeNode* parent, int row, TreeNode* node)
{
    Q_ASSERT(parent);
    Q_ASSERT(node);
    Q_ASSERT(row >= 0 && row <= parent->children.size());

    const QModelIndex parent_index = indexOfNode(parent);

    beginInsertRows(parent_index, row, row);
    node->parent = parent;
    parent->children.insert(row, node);
    endInsertRows();
}

void TreeModel::removeChildNode(TreeNode* node)
{
    Q_ASSERT(node);
    Q_ASSERT(node->parent);

    TreeNode* parent = node->parent;
    const int row = parent->children.indexOf(node);
    Q_ASSERT(row >= 0);

    const QModelIndex parent_index = indexOfNode(parent);

    beginRemoveRows(parent_index, row, row);
    TreeNode* removed = parent->children.takeAt(row);
    removed->parent = nullptr;
    // 先让视图完成索引失效，再释放节点，避免悬垂 internalPointer。
    endRemoveRows();
    delete removed;
}

void TreeModel::moveChildNode(TreeNode* parent, int from, int to)
{
    Q_ASSERT(parent);
    Q_ASSERT(from >= 0 && from < parent->children.size());
    Q_ASSERT(to >= 0 && to < parent->children.size());
    if (from == to)
        return;

    const int destination = (to > from) ? (to + 1) : to;
    const QModelIndex parent_index = indexOfNode(parent);

    if (!beginMoveRows(parent_index, from, from, parent_index, destination))
        return;

    TreeNode* node = parent->children.takeAt(from);
    parent->children.insert(to, node);
    endMoveRows();
}

void TreeModel::reconcileAllFromQuery()
{
    Q_ASSERT(modelQuery_);
    const QVariantList models = modelQuery_->listModels();

    std::unordered_map<Index, TreeNode*> existing_models;
    for (TreeNode* child : rootNode->children) {
        if (child->nodeType == TreeNode::NodeType::Model)
            existing_models[child->nodeId] = child;
    }

    std::vector<std::pair<Index, ModelNodeInfo>> model_infos;
    model_infos.reserve(static_cast<size_t>(models.size()));
    std::unordered_set<Index> desired_model_ids;
    for (const QVariant& value : models) {
        const Index model_id = value.toMap()["model_id"].toInt();
        desired_model_ids.insert(model_id);
        model_infos.emplace_back(model_id, queryModel(model_id));
    }

    const QVector<TreeNode*> existing = rootNode->children;
    for (TreeNode* node : existing) {
        if (node->nodeType == TreeNode::NodeType::Model && desired_model_ids.count(node->nodeId) == 0)
            removeChildNode(node);
    }

    for (int i = 0; i < static_cast<int>(model_infos.size()); ++i) {
        auto it = existing_models.find(model_infos[i].first);
        if (it == existing_models.end()) {
            insertChildNode(rootNode, i, buildModelNode(model_infos[i].second));
            continue;
        }

        TreeNode* node = it->second;
        const int row = rootNode->children.indexOf(node);
        if (row != i)
            moveChildNode(rootNode, row, i);
        syncModelNode(node, model_infos[i].second);
    }

    pruneStaleVisibility();
    rebuildComponentLookup();
}

void TreeModel::syncModelNode(TreeNode* node, const ModelNodeInfo& info)
{
    const int old_visibility = visibilityState(node);
    if (node->name != info.name) {
        node->name = info.name;
        notifyNodeData(node, { NameRole });
    }

    std::unordered_map<Index, TreeNode*> existing_components;
    for (TreeNode* child : node->children) {
        if (child->nodeType == TreeNode::NodeType::Component)
            existing_components[child->nodeId] = child;
    }

    std::unordered_set<Index> desired_component_ids;
    for (const ComponentNodeInfo& component : info.components)
        desired_component_ids.insert(component.id);

    const QVector<TreeNode*> existing = node->children;
    for (TreeNode* child : existing) {
        if (child->nodeType == TreeNode::NodeType::Component && desired_component_ids.count(child->nodeId) == 0)
            removeChildNode(child);
    }

    for (int i = 0; i < info.components.size(); ++i) {
        const ComponentNodeInfo& component_info = info.components[i];
        auto it = existing_components.find(component_info.id);
        if (it == existing_components.end()) {
            insertChildNode(node, i, buildComponentNode(component_info));
            continue;
        }

        TreeNode* component = it->second;
        const int row = node->children.indexOf(component);
        if (row != i)
            moveChildNode(node, row, i);
        syncComponentNode(component, component_info);
    }

    const QString number = QString::number(node->children.size());
    if (node->number != number) {
        node->number = number;
        notifyNodeData(node, { NumberRole });
    }
    // 空模型沿用始终可见的约定。
    if (node->children.isEmpty())
        node->isVisible = true;
    if (visibilityState(node) != old_visibility)
        notifyNodeData(node, { IsVisibleRole, VisibilityStateRole });
}

void TreeModel::syncComponentNode(TreeNode* node, const ComponentNodeInfo& info)
{
    const int old_visibility = visibilityState(node);
    if (node->name != info.name) {
        node->name = info.name;
        notifyNodeData(node, { NameRole });
    }

    TreeNode* mesh = findChildOfType(node, TreeNode::NodeType::Mesh);
    TreeNode* geometry = findChildOfType(node, TreeNode::NodeType::Geometry);

    if (!info.has_mesh && mesh)
        removeChildNode(mesh);
    if (!info.has_geometry && geometry)
        removeChildNode(geometry);

    mesh = findChildOfType(node, TreeNode::NodeType::Mesh);
    if (info.has_mesh) {
        if (!mesh) {
            auto* created = buildMeshNode(info.mesh);
            // 新子树插入前应用已到达的管线回传，行插入通知也不得暴露默认全显状态。
            created->parent = node;
            created->isVisible = subVisibility(node->nodeId).mesh;
            syncSubNodes(created, false);
            insertChildNode(node, 0, created);
        } else {
            const int row = node->children.indexOf(mesh);
            if (row != 0)
                moveChildNode(node, row, 0);
            syncMeshNode(mesh, info.mesh);
        }
    }

    geometry = findChildOfType(node, TreeNode::NodeType::Geometry);
    if (info.has_geometry) {
        const int target_row = info.has_mesh ? 1 : 0;
        if (!geometry) {
            insertChildNode(node, target_row, buildGeometryNode(info.geometry));
        } else {
            const int row = node->children.indexOf(geometry);
            if (row != target_row)
                moveChildNode(node, row, target_row);
            syncGeometryNode(geometry, info.geometry);
        }
    }

    // 子树结构可能已改变聚合状态；同步只负责通知本次显隐赋值引起的变化。
    const int before_sync = visibilityState(node);
    const bool changed = syncSubNodes(node, true);
    const int visibility = visibilityState(node);
    if (visibility != old_visibility && visibility == before_sync)
        notifyNodeData(node, { IsVisibleRole, VisibilityStateRole });
    if (changed || visibility != old_visibility)
        notifyAncestors(node);
}

void TreeModel::syncCountChildren(TreeNode* node, std::span<const CountChildSpec> specs)
{
    auto findSpec = [specs](TreeNode::NodeType type) -> const CountChildSpec* {
        for (const CountChildSpec& spec : specs) {
            if (spec.type == type)
                return &spec;
        }
        return nullptr;
    };

    const QVector<TreeNode*> existing = node->children;
    for (TreeNode* child : existing) {
        const CountChildSpec* spec = findSpec(child->nodeType);
        if (spec && spec->count <= 0)
            removeChildNode(child);
    }

    int target_row = 0;
    for (const CountChildSpec& spec : specs) {
        if (spec.count <= 0)
            continue;

        TreeNode* child = findChildOfType(node, spec.type);
        if (!child) {
            auto* created = new TreeNode(spec.name, QString::number(spec.count));
            created->nodeId = next_fake_id_--;
            created->nodeType = spec.type;
            // 网格维度入树时带上已有显隐，供类型节点和父节点计算三态。
            if (node->nodeType == TreeNode::NodeType::Mesh)
                created->isVisible = node->isVisible;
            insertChildNode(node, target_row, created);
        } else {
            const int row = node->children.indexOf(child);
            if (row != target_row)
                moveChildNode(node, row, target_row);
            const QString number = QString::number(spec.count);
            if (child->number != number) {
                child->number = number;
                notifyNodeData(child, { NumberRole });
            }
        }
        ++target_row;
    }
}

void TreeModel::syncMeshNode(TreeNode* node, const MeshNodeInfo& info)
{
    const QString number = QString::number(info.edge_count + info.face_count + info.solid_count);
    if (node->number != number) {
        node->number = number;
        notifyNodeData(node, { NumberRole });
    }

    std::array<CountChildSpec, std::size(kMeshChildren)> specs;
    for (std::size_t i = 0; i < std::size(kMeshChildren); ++i) {
        specs[i] = { kMeshChildren[i].type, kMeshChildren[i].name,
            meshChildCount(info, kMeshChildren[i].type) };
    }
    syncCountChildren(node, specs);
    for (const ChildTypeName& spec : kMeshChildren) {
        if (spec.type == TreeNode::NodeType::D1)
            continue;
        if (auto* group = findChildOfType(node, spec.type)) {
            const auto& types = spec.type == TreeNode::NodeType::D2 ? info.cell_types.face_type_counts : info.cell_types.solid_type_counts;
            syncCellTypeChildren(group, types);
        }
    }
    syncSubNodes(node, true);
}

void TreeModel::syncCellTypeChildren(TreeNode* group, const std::map<int, Index>& type_counts)
{
    const int dimension = meshDimension(*group);
    // 删除已不存在的类型，保留节点仍按类型号排列。
    const auto existing = group->children;
    for (auto* child : existing) {
        if (!type_counts.contains(child->cellType))
            removeChildNode(child);
    }

    // 按类型号逐行复用已有节点，插入新类型时由行通知维护持久索引。
    int row = 0;
    for (const auto& [type, count] : type_counts) {
        const QString number = QString::number(count);
        auto* child = row < group->children.size() ? group->children.at(row) : nullptr;
        if (!child || child->cellType != type) {
            auto* created = new TreeNode(cellTypeName(dimension, type), number);
            created->nodeId = next_fake_id_--;
            created->nodeType = TreeNode::NodeType::CellType;
            created->cellType = type;
            created->isVisible = group->isVisible;
            insertChildNode(group, row, created);
        } else if (child->number != number) {
            child->number = number;
            notifyNodeData(child, { NumberRole });
        }
        ++row;
    }
}

void TreeModel::syncGeometryNode(TreeNode* node, const GeometryNodeInfo& info)
{
    const QString number = QString::number(info.vertex_count + info.edge_count + info.face_count + info.solid_count);
    if (node->number != number) {
        node->number = number;
        notifyNodeData(node, { NumberRole });
    }

    std::array<CountChildSpec, std::size(kGeometryChildren)> specs;
    for (std::size_t i = 0; i < std::size(kGeometryChildren); ++i) {
        specs[i] = { kGeometryChildren[i].type, kGeometryChildren[i].name,
            geometryChildCount(info, kGeometryChildren[i].type) };
    }
    syncCountChildren(node, specs);
    syncSubNodes(node, true);
}

void TreeModel::flushPendingRefresh()
{
    refresh();
}

bool TreeModel::requestVisibility(const QModelIndex& idx, bool visible)
{
    if (!idx.isValid() || idx.model() != this)
        return false;
    const auto* target = getNode(idx);
    const int component_id = data(idx, ComponentIdRole).toInt();
    if (const int dimension = meshDimension(*target); dimension != 0) {
        emit meshCellVisibilityRequested(component_id, dimension, target->cellType, visible);
        return true;
    }
    if (!data(idx, CanToggleVisibilityRole).toBool())
        return false;
    const int object_id = target->nodeType == TreeNode::NodeType::Model ? target->nodeId : component_id;
    emit visibilityRequested(static_cast<int>(target->nodeType), object_id, visible);
    return true;
}

void TreeModel::requestAllVisibility(bool visible)
{
    for (int row = 0; row < rowCount(); ++row)
        requestVisibility(index(row, 0), visible);
}

void TreeModel::invalidateMeshCellTypeCounts(Index component_id)
{
    mesh_cell_type_counts_.erase(component_id);
}

void TreeModel::syncComponentVisibility(Index component_id, bool mesh_visible, bool geometry_visible)
{
    if (component_id < 0 || (modelQuery_ && !modelQuery_->hasComponent(component_id)))
        return;

    auto& sub = sub_visibility_[component_id];
    sub.mesh = mesh_visible;
    sub.geometry = geometry_visible;
    const auto it = component_lookup_.find(component_id);
    if (it == component_lookup_.end())
        return; // 节点尚未入树：保留管线回传，结构同步创建后再应用。

    if (syncSubNodes(it->second, true))
        notifyAncestors(it->second);
}

void TreeModel::syncMeshCellVisibility(Index component_id, const QVariantList& hidden_counts)
{
    if (component_id < 0 || (modelQuery_ && !modelQuery_->hasComponent(component_id)))
        return;
    auto& counts = sub_visibility_[component_id].hidden_counts;
    // 未回传的维度沿用原计数，空映射则清除该维度原有的隐藏计数。
    counts.resize(hidden_counts.size());
    bool changed = false;
    for (qsizetype i = 0; i < hidden_counts.size(); ++i) {
        if (!hidden_counts[i].isValid() || counts[i] == hidden_counts[i])
            continue;
        counts[i] = hidden_counts[i];
        changed = true;
    }
    if (!changed)
        return;

    const auto it = component_lookup_.find(component_id);
    if (it == component_lookup_.end())
        return;
    auto* mesh = findChildOfType(it->second, TreeNode::NodeType::Mesh);
    if (!mesh)
        return;

    // 叶节点和祖先的眼睛都由当前隐藏数量派生，统一通知界面刷新。
    const auto notify = [this](auto&& self, TreeNode* node) -> void {
        notifyNodeData(node, { IsVisibleRole, VisibilityStateRole });
        for (auto* child : node->children)
            self(self, child);
    };
    notify(notify, mesh);
    notifyAncestors(mesh);
}

QModelIndex TreeModel::findIndexByNodeId(int nodeId, int depth) const
{
    std::function<QModelIndex(TreeNode*, const QModelIndex&, int)> find =
        [&](TreeNode* parent, const QModelIndex& parentIdx, int currentDepth) -> QModelIndex {
            for (int i = 0; i < parent->children.size(); ++i) {
                TreeNode* child = parent->children[i];
                QModelIndex childIdx = createIndex(i, 0, child);
                if (child->nodeId == nodeId && currentDepth == depth)
                    return childIdx;
                QModelIndex found = find(child, childIdx, currentDepth + 1);
                if (found.isValid())
                    return found;
            }
            return QModelIndex();
        };
    return find(rootNode, QModelIndex(), 0);
}

QVariantList TreeModel::findComponentIndexes(const QList<int>& componentIds) const
{
    if (componentIds.isEmpty())
        return {};

    std::unordered_map<int, QModelIndex> indexes;
    indexes.reserve(componentIds.size());
    for (const int id : componentIds)
        indexes.try_emplace(id);

    auto missing_count = indexes.size();
    for (const TreeNode* model : rootNode->children) {
        if (missing_count == 0)
            break;
        for (int row = 0; row < model->children.size(); ++row) {
            TreeNode* component = model->children[row];
            const auto found = indexes.find(component->nodeId);
            if (found == indexes.end() || found->second.isValid())
                continue;
            found->second = createIndex(row, 0, component);
            if (--missing_count == 0)
                break;
        }
    }

    QVariantList result;
    result.reserve(componentIds.size());
    for (const int id : componentIds)
        result.push_back(QVariant::fromValue(indexes.at(id)));
    return result;
}

void TreeModel::setModelQuery(QObject* query)
{
    QModelQuery* next = qobject_cast<QModelQuery*>(query);
    if (next == modelQuery_)
        return;

    refresh_timer_->stop();
    refresh_pending_ = false;
    sub_visibility_.clear();
    mesh_cell_type_counts_.clear();
    component_lookup_.clear();

    beginResetModel();
    delete rootNode;
    rootNode = new TreeNode("root");
    rootNode->nodeId = -1;
    next_fake_id_ = -2;
    endResetModel();

    modelQuery_ = next;
    if (next)
        refresh();
}
