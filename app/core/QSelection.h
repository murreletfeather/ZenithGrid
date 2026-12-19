#ifndef  Q_SELECTION_H
#define Q_SELECTION_H 
#include <QObject>
#include <QVariantList>
#include <qqmlintegration.h>
#include "Selection.h"

/**
 * @brief 把 ElementEnum::Type 暴露为 QML 类型 Element
 * @note 枚举值未导出到 QML，QML 侧取不到 Element.Face。
 */
class Element : public QObject, public ElementEnum {
    Q_OBJECT
    QML_ELEMENT
public:
    Q_ENUM(Type)
};

/**
 * @brief Selection类的QML交互接口。Selection可以存于QSelection中，就可以在QML代码中进行交互。C++中使用new来创建对象，QML中为只读对象
 *
 * @note data_ 恒指向有效 Selection；空指针输入时重置为空选择，未选择按内容判定。
 */
class QSelection : public QObject {
    Q_OBJECT
    QML_ELEMENT

public:
    QSelection()
        : data_(std::make_shared<Selection>())
    {
    }
    QSelection(std::unique_ptr<Selection> data)
        : data_(data ? std::shared_ptr<Selection>(std::move(data)) : std::make_shared<Selection>())
    {
    }

    /**
     * 存入
     * @param data 待存入的数据；空指针时重置为空选择
     * @note 与构造函数接管独占所有权不同，此处共享同一份数据：QArgObject 转换时经
     *       get() 交给参数值持有，QML 侧应按只读对待。
     */
    void set(std::shared_ptr<Selection> data)
    {
        data_ = data ? std::move(data) : std::make_shared<Selection>();
    }
    /** @brief 从组件查询结果或对象树提示初始化显式组件选择。 */
    Q_INVOKABLE void setComponentIds(const QList<Index>& ids)
    {
        auto data = std::make_shared<Selection>();
        data->type = ElementEnum::Component;
        data->ids.assign(ids.begin(), ids.end());
        data_ = std::move(data);
    }
    /**
     * 取出
     * @return 存储的Selection对象
     */
    std::shared_ptr<Selection> get() { return data_; }

    /**
     * @brief 获取该选择的数组大小
     * @return 存储数组大小
     */
    Q_INVOKABLE size_t size()
    {
        return data_->ids.size();
    }
    /**
     * @brief 获取选中数据的类型枚举值
     * @return 类型枚举值
     */
    Q_INVOKABLE Element::Type type() { return data_->type; }
    /**
     * @brief ids 返回选择对象的id值表的第i个元素
     * @param i   想要返回第几个元素
     * @return    int类
     */
    Q_INVOKABLE int ids(int i)
    {
        return data_->ids[i];
    }
    /**
     * @brief 返回选中对象的模型 ID
     * @return 模型id
     */
    Q_INVOKABLE Index getComponentId()
    {
        return data_->component_id;
    }
    Q_INVOKABLE QVariantList getAsComponentIds()
    {
        QVariantList list;
        if (data_->type == ElementEnum::Component) {
            for (auto id : data_->ids)
                list.append(id);
        }
        return list;
    }

private:
    std::shared_ptr<Selection> data_;
};

#endif //  Q_SELECTION_H
