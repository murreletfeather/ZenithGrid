#pragma once
#include "IAttributeRenderStrategy.h"
#include "AttributeOperator.h"
#include <array>

class vtkGlyph3D;
class AttriRenderStrategyVector : public IAttributeRenderStrategy {
public:
    void render(
        AttributeOperator op,
        const std::string& attr_name,
        std::map<std::string, std::any> args) override;

    /** @brief 当前属性所用单元变化时刷新输入，网格重载时恢复同名向量及缩放。 */
    void refreshInput(AttributeOperator op, const MeshDataSnapshot& previous, const MeshDataSnapshot& current);

private:
    /** @brief 判断当前向量属性所需的显隐记录或过滤条件是否变化。 */
    bool glyphInputChanged(AttributeOperator& op, const MeshDataSnapshot& previous, const MeshDataSnapshot& current) const;
    /** @brief 用当前属性所属域的中心点和向量替换箭头输入。 */
    void setGlyphInput(AttributeOperator& op, vtkGlyph3D& glyph);
    /** @brief 为有效的向量属性安装箭头过滤器与绘制样式。 */
    void createGlyph3D(AttributeOperator& op, const std::array<double, 3>& color, double scale);
    std::string attribute_;
    ElementType domain_ { ElementType::VERTEX };
};