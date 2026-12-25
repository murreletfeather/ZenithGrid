#ifndef SELECTION_H
#define SELECTION_H
#include <vector>
#include "Core.h"

/**
 * @brief 元素类型枚举（plugins / model / python 共用）
 *
 * 保持 unscoped enum：外层 ElementEnum 已提供作用域。
 *
 * @todo 与 core::SelectMode 合并为单一枚举，只保留一个 None（见 core/Core.h）。
 */
class ElementEnum {
public:
    enum Type
    {
        None,
        Solid,
        Face,
        Edge,
        Vertex,
        GeometrySolid,
        GeometryFace,
        GeometryEdge,
        GeometryVertex,
        Component
    };
};

//! @brief 存储选择的对象
struct Selection {
    //! @brief 选择对象的id序列
    //! @note Vertex 类型为全局点 id（MeshIDMap 分配，经 ModelLayer::pointIdMap()
    //!       可解析为 (component_id, 局部点 id)）；
    //!       Edge 类型为稳定局部边 id（跨拓扑编辑有效，物化边与面边同表），
    //!       id 查询缺失（防御路径）时为两个端点局部点 id 两两排列。
    std::vector<Index> ids;
    //! @brief 选择对象的类型，缺省 ElementEnum::None 表示尚未选择
    ElementEnum::Type type { ElementEnum::None };
    //! @brief 选择对象所属组件 id，缺省 -1 表示未携带组件身份
    //! @note 只作先验信息：功能优先从选择集自身解析所属组件，不强制依赖此字段；
    //!       为 -1 时消费方可回退到 FeatureContext::activeComponent() 的对象树提示；
    //!       视口组件选择导出的 Selection 恒为 -1（ids 已是组件 id）。
    Index component_id { -1 };
};
#endif // SELECTION_H
