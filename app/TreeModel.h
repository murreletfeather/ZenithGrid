#pragma once

#include <QAbstractItemModel>
#include <QList>
#include <QVariant>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>
#include <map>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>

#include "QModelQuery.h"
#include "SessionQuery.h"

class QTimer;

/** @brief 对象树节点；维度和单元类型共同确定网格类型叶的身份。 */
struct TreeNode {
    enum class NodeType {
        Model,
        Component,
        Mesh,
        Geometry,
        D2,
        D3,
        Vertex,
        Edge,
        Face,
        Solid,
        CellType,
        D1
    };

    QString name;
    QString number;
    int nodeId = -1;
    NodeType nodeType = NodeType::Component;
    bool isVisible = true;
    int cellType = -1;
    QVector<TreeNode*> children;
    TreeNode* parent = nullptr;

    TreeNode(const QString& n, const QString& num = "", TreeNode* p = nullptr)
        : name(n), number(num), parent(p)
    {
        if (p)
            p->children << this;
    }

    ~TreeNode() { qDeleteAll(children); }
};

class TreeModel : public QAbstractItemModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(TreeModel)
    Q_PROPERTY(QObject* modelQuery READ getModelQuery WRITE setModelQuery REQUIRED)

public:
    enum TreeRole {
        NameRole = Qt::UserRole + 1,
        NumberRole,
        NodeIdRole,
        IsVisibleRole,
        ComponentIdRole,
        NodeTypeRole,
        VisibilityStateRole,
        CanToggleVisibilityRole
    };
    Q_ENUM(TreeRole)
    explicit TreeModel(QObject* parent = nullptr);
    ~TreeModel();

    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    //! @brief 统一对账入口；普通刷新不 reset，只有查询替换/清空才 reset。
    Q_INVOKABLE bool refresh();
    //! @brief 所有数据/结构通知的唯一入口，经 50ms 定时器合并后统一对账。
    Q_INVOKABLE void requestRefresh();
    //! @brief 只发送节点显隐意图；展示状态由管线回传后更新。
    Q_INVOKABLE bool requestVisibility(const QModelIndex& idx, bool visible);
    Q_INVOKABLE QModelIndex findIndexByNodeId(int nodeId, int depth) const;
    //! @brief 按输入顺序批量查找组件行，未入树的组件返回无效索引。
    Q_INVOKABLE QVariantList findComponentIndexes(const QList<int>& componentIds) const;
    //! @brief 按模型发送全部节点的显隐请求，不提前修改展示副本。
    Q_INVOKABLE void requestAllVisibility(bool visible);
    /** @brief 模型通知使指定组件的类型统计缓存失效。 */
    Q_INVOKABLE void invalidateMeshCellTypeCounts(Index component_id);

    /**
     * @brief 接收 GUI 管线回传的完整组件显隐结果（不是用户显隐命令）
     * @param component_id 组件 id；组件尚未入树时只保存，结构同步创建后应用
     * @param mesh_visible 网格总开关
     * @param geometry_visible 几何总开关
     * @param hidden_faces 隐藏的原始面单元类型
     * @param hidden_solids 隐藏的原始体单元类型
     * @param edges_visible 独立边的维度开关
     * @note 这是显隐状态唯一写入点；对象树的用户入口只发请求。
     */
    Q_INVOKABLE void syncComponentVisibility(Index component_id, bool mesh_visible, bool geometry_visible,
        const QVariantList& hidden_faces, const QVariantList& hidden_solids, bool edges_visible = true);

    QObject* getModelQuery() const { return modelQuery_; }
    /** @brief 更换查询时清理统计与显隐副本；相同查询保留节点和管线回传。 */
    void setModelQuery(QObject* query);

signals:
    /** @brief 请求模型、组件、Mesh 或 Geometry 显隐；object_id 为真实模型或组件身份。 */
    void visibilityRequested(int node_type, int object_id, bool visible);
    /** @brief 请求调整单元类型或整个维度（cell_type=-1），最终状态由 GUI 管线回传。 */
    void meshCellVisibilityRequested(int component_id, int dimension, int cell_type, bool visible);

private:
    /** @brief 本轮网格对账数据；总量为轻量查询，类型列表复用按通知失效的缓存。 */
    struct MeshNodeInfo {
        int edge_count = 0;
        int face_count = 0;
        int solid_count = 0;
        session::MeshCellTypeCounts cell_types;
    };
    struct GeometryNodeInfo {
        int vertex_count = 0;
        int edge_count = 0;
        int face_count = 0;
        int solid_count = 0;
    };
    struct ComponentNodeInfo {
        Index id = -1;
        QString name;
        bool has_mesh = false;
        bool has_geometry = false;
        MeshNodeInfo mesh;
        GeometryNodeInfo geometry;
    };
    struct ModelNodeInfo {
        Index id = -1;
        QString name;
        int component_count = 0;
        QVector<ComponentNodeInfo> components;
    };
    //! @brief GUI 管线回传的组件总开关与类型过滤。
    struct SubVisibility {
        bool mesh = true;
        bool geometry = true;
        bool edges = true;
        std::set<int> hidden_faces;
        std::set<int> hidden_solids;
    };

    static int meshChildCount(const MeshNodeInfo& info, TreeNode::NodeType type);
    static int geometryChildCount(const GeometryNodeInfo& info, TreeNode::NodeType type);

    TreeNode* getNode(const QModelIndex& index) const;
    /** @brief 按组件保存的管线开关递归同步子节点展示状态，返回是否发生变化。 */
    bool syncSubNodes(TreeNode* node, bool notify);
    /** @brief 读取管线回传的类型过滤，不修改显隐状态或创建缓存项。 */
    bool isCellTypeHidden(Index component_id, int dimension, int cell_type) const;
    /** @brief 聚合节点的全显、部分显示和全隐状态。 */
    int visibilityState(const TreeNode* node) const;
    /** @brief 只通知祖先节点，不重复发送已单独处理的子树。 */
    void notifyAncestors(TreeNode* node);
    const SubVisibility& subVisibility(Index component_id) const;

    /** @brief 为本轮对账准备模型及组件数据，复用按通知失效的类型统计缓存。 */
    ModelNodeInfo queryModel(Index model_id);
    /** @brief 填充组件展示数据；仅缓存缺失时显式统计原始网格类型。 */
    void fillComponentData(ComponentNodeInfo& info);

    TreeNode* buildModelNode(const ModelNodeInfo& info);
    TreeNode* buildComponentNode(const ComponentNodeInfo& info);
    TreeNode* buildMeshNode(const MeshNodeInfo& info);
    TreeNode* buildGeometryNode(const GeometryNodeInfo& info);

    void syncModelNode(TreeNode* node, const ModelNodeInfo& info);
    void syncComponentNode(TreeNode* node, const ComponentNodeInfo& info);
    void syncMeshNode(TreeNode* node, const MeshNodeInfo& info);
    /** @brief 在同一维度内按单元类型协调叶节点，保留未移除节点的身份和持久索引。 */
    void syncCellTypeChildren(TreeNode* group, const std::map<int, Index>& type_counts);
    void syncGeometryNode(TreeNode* node, const GeometryNodeInfo& info);

    struct CountChildSpec {
        TreeNode::NodeType type;
        const char* name;
        int count = 0;
    };
    void syncCountChildren(TreeNode* node, std::span<const CountChildSpec> specs);

    void insertChildNode(TreeNode* parent, int row, TreeNode* node);
    void removeChildNode(TreeNode* node);
    void moveChildNode(TreeNode* parent, int from, int to);
    QModelIndex indexOfNode(TreeNode* node) const;
    void notifyNodeData(TreeNode* node, const QVector<int>& roles);

    void pruneStaleVisibility();
    void reconcileAllFromQuery();
    //! @brief 重建渲染回传使用的组件查找缓存；结构对账不依赖该索引。
    void rebuildComponentLookup();
    /** @brief 定时处理已合并的树刷新请求。 */
    void flushPendingRefresh();

    TreeNode* rootNode = nullptr;
    QModelQuery* modelQuery_ = nullptr;
    int next_fake_id_ = -2;
    QTimer* refresh_timer_ = nullptr;
    bool refresh_pending_ = false;
    bool refreshing_ = false;
    //! @brief GUI 管线回传的显隐结果；缺省为可见。
    std::unordered_map<Index, SubVisibility> sub_visibility_;
    std::map<Index, session::MeshCellTypeCounts> mesh_cell_type_counts_; //> 仅在类型统计缓存缺失时扫描单元
    //! @brief 渲染回传的组件节点查找缓存；仅用于显隐同步，不参与结构权威。
    std::unordered_map<Index, TreeNode*> component_lookup_;
};
