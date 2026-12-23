#include "MeshActorSelectOp.h"
#include "MeshActor.h"

#include <algorithm>
#include <unordered_set>
#include <vtkDataSetAttributes.h>
#include <vtkExtractSelection.h>
#include <vtkIdTypeArray.h>
#include <vtkLine.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSelection.h>
#include <vtkSelectionNode.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>
#include <vtkImplicitFunction.h>
#include <vtkPlane.h>

namespace {
/** @brief 按原次序构造用于高亮的可见 ID 子集。 */
vtkSmartPointer<vtkIdTypeArray> visibleIds(vtkIdTypeArray& selected_ids, const auto& keep)
{
    auto ids = vtkSmartPointer<vtkIdTypeArray>::New();
    ids->SetName(selected_ids.GetName());
    for (vtkIdType i = 0; i < selected_ids.GetNumberOfValues(); ++i) {
        const auto id = selected_ids.GetValue(i);
        if (keep(id))
            ids->InsertNextValue(id);
    }
    return ids;
}
}

MeshActorSelectOpFactory::MeshActorSelectOpFactory() = default;
MeshActorSelectOpFactory::MeshActorSelectOpFactory(std::weak_ptr<MeshActor> mesh_actor)
    : mesh_actor_(mesh_actor)
{
}

std::optional<MeshActorSelectOp> MeshActorSelectOpFactory::lock()
{
    if (auto mesh_actor = mesh_actor_.lock()) {
        return { mesh_actor };
    }
    return { };
}

MeshActorSelectOp::MeshActorSelectOp(std::shared_ptr<MeshActor> mesh_actor)
    : mesh_actor_(mesh_actor)
{
    if (!mesh_actor_) {
        throw std::runtime_error("MeshActorSelectOp: mesh_actor is nullptr");
    }
}

vtkProp& MeshActorSelectOp::getSolidActor()
{
    return *mesh_actor_->solid_actor_;
}

vtkProp& MeshActorSelectOp::getFaceActor()
{
    return *mesh_actor_->face_actor_;
}

vtkProp& MeshActorSelectOp::getEdgeActor()
{
    return *mesh_actor_->edge_actor_;
}

vtkPoints* MeshActorSelectOp::getPoints() const
{
    return mesh_actor_->points_.Get();
}

const std::vector<unsigned char>& MeshActorSelectOp::getSelectablePoints() const
{
    return *mesh_actor_->data_snapshot_->selectable_points;
}

vtkUnstructuredGrid* MeshActorSelectOp::getClippedSolidData() const
{
    // 数据层快照始终发布合法的体数据（无过滤时复用原始体、全滤空为空网格）。
    if (auto* snap = mesh_actor_->data_snapshot_.get())
        return snap->clipped_solids.Get();
    return nullptr;
}

vtkIdType MeshActorSelectOp::getOriginalSolidCount() const
{
    return mesh_actor_->solid_data_->GetNumberOfCells();
}

bool MeshActorSelectOp::isVisible() const
{
    return mesh_actor_->isVisible();
}

bool MeshActorSelectOp::hasHiddenCells() const
{
    const auto& data = mesh_actor_->data_snapshot_;
    return data && data->hasHiddenCells();
}

MeshActorSelectOp::SelectionData MeshActorSelectOp::visibleSelectionData() const
{
    const auto& mesh = *mesh_actor_;
    // 普通样式的体表面已应用裁剪和标量范围，只有内部线框样式才使用提边结果。
    const bool isolated = mesh.data_snapshot_ && mesh.data_snapshot_->elements_isolated;
    const auto& solids = mesh.getRenderStyle() == MeshRenderStyle::WireframeInternal && !isolated
        ? mesh.solid_internal_edges_ : mesh.solid_surface_;
    return { mesh.visible_faces_, mesh.visible_edges_, solids };
}

const std::vector<vtkIdType>& MeshActorSelectOp::hiddenFaceIds() const
{
    return mesh_actor_->data_snapshot_->hidden_face_ids;
}

vtkSmartPointer<vtkIdTypeArray> MeshActorSelectOp::visibleVertexIds(vtkIdTypeArray* ids, const SelectionData& data) const
{
    if (ids->GetNumberOfValues() == 0)
        return ids;
    const auto* selected = ids->GetPointer(0);
    std::unordered_set<vtkIdType> hidden(selected, selected + ids->GetNumberOfValues());

    // 可见单元可能与隐藏单元共用坐标表，只有被可见连通性引用的点才保留。
    for (const auto& poly : data) {
        if (!poly)
            continue;
        auto* original_ids = vtkIdTypeArray::SafeDownCast(poly->GetPointData()->GetArray("vtkOriginalPointIds"));
        auto* ghosts = poly->GetCellGhostArray();
        for (vtkIdType cell = 0; cell < poly->GetNumberOfCells() && !hidden.empty(); ++cell) {
            if (ghosts && (ghosts->GetValue(cell) & vtkDataSetAttributes::HIDDENCELL))
                continue;
            vtkIdType size = 0;
            const vtkIdType* points = nullptr;
            poly->GetCellPoints(cell, size, points);
            for (vtkIdType i = 0; i < size; ++i)
                hidden.erase(original_ids ? original_ids->GetValue(points[i]) : points[i]);
        }
        if (hidden.empty())
            return ids;
    }
    return visibleIds(*ids, [&](vtkIdType id) { return !hidden.contains(id); });
}

vtkSmartPointer<vtkIdTypeArray> MeshActorSelectOp::visibleSolidIds(vtkIdTypeArray* ids) const
{
    const auto& mesh = *mesh_actor_;
    if (!mesh.data_snapshot_ || mesh.data_snapshot_->hidden_solid_ids.empty())
        return ids;

    // 按原始体 ID 过滤，供高亮和局部取消选择共用。
    const auto& hidden = mesh.data_snapshot_->hidden_solid_ids;
    return visibleIds(*ids, [&](vtkIdType id) {
        return id >= 0 && id < mesh.solid_data_->GetNumberOfCells()
            && !std::binary_search(hidden.begin(), hidden.end(), id);
    });
}

void MeshActorSelectOp::updateHighlightIds(vtkExtractSelection& extract, vtkIdTypeArray* selected_ids) const
{
    auto* selection = vtkSelection::SafeDownCast(extract.GetInputDataObject(1, 0));
    auto* node = selection->GetNode(0u);
    auto ids = vtkSmartPointer<vtkIdTypeArray>(selected_ids);
    if (hasHiddenCells()) {
        ids = node->GetFieldType() == vtkSelectionNode::POINT
            ? visibleVertexIds(selected_ids, visibleSelectionData()) : visibleSolidIds(selected_ids);
    }
    if (node->GetSelectionList() != ids.GetPointer())
        node->SetSelectionList(ids);
}

vtkSmartPointer<vtkExtractSelection> MeshActorSelectOp::extractSolid(vtkIdTypeArray* ids)
{
    vtkNew<vtkSelectionNode> selectionNode;
    selectionNode->SetFieldType(vtkSelectionNode::CELL);
    selectionNode->SetContentType(vtkSelectionNode::INDICES);
    selectionNode->SetSelectionList(ids);

    vtkNew<vtkSelection> selection;
    selection->SetNode("s", selectionNode);

    vtkNew<vtkExtractSelection> extractSelection;
    extractSelection->SetInputData(0, mesh_actor_->solid_data_.GetPointer());
    extractSelection->SetInputData(1, selection);

    return extractSelection;
}

vtkSmartPointer<vtkExtractSelection> MeshActorSelectOp::extractVertex(vtkIdTypeArray* ids)
{
    vtkNew<vtkSelectionNode> selectionNode;
    selectionNode->SetFieldType(vtkSelectionNode::POINT); // 从 points 中选取点
    selectionNode->SetContentType(vtkSelectionNode::INDICES);
    selectionNode->SetSelectionList(ids);

    vtkNew<vtkSelection> selection;
    selection->SetNode("v", selectionNode);

    vtkNew<vtkExtractSelection> extractSelection;
    extractSelection->SetInputData(0, mesh_actor_->solid_data_.GetPointer()); // 面/边/体数据共享同一组件私有点集，这里谁都行
    extractSelection->SetInputData(1, selection);

    return extractSelection;
}

vtkSmartPointer<vtkPolyData> MeshActorSelectOp::extractEdge(std::vector<std::array<vtkIdType, 2>>& ids)
{
    // 创建包含选中边的PolyData
    vtkNew<vtkPolyData> edgePolyData;
    vtkNew<vtkPoints> points;
    vtkNew<vtkCellArray> lines;

    // 获取原始点数据
    vtkPoints* originalPoints = mesh_actor_->solid_data_->GetPoints();
    if (!originalPoints) {
        return nullptr;
    }

    // 添加选中的边
    vtkIdType numIds = ids.size();
    for (vtkIdType i = 0; i < numIds; i++) {
        vtkIdType ptId1 = ids.at(i)[0];
        vtkIdType ptId2 = ids.at(i)[1];

        // 检查点ID是否有效
        if (ptId1 >= 0 && ptId1 < originalPoints->GetNumberOfPoints() && ptId2 >= 0 && ptId2 < originalPoints->GetNumberOfPoints()) {

            // 获取原始点坐标
            double pt1[3], pt2[3];
            originalPoints->GetPoint(ptId1, pt1);
            originalPoints->GetPoint(ptId2, pt2);

            // 添加点
            vtkIdType newPtId1 = points->InsertNextPoint(pt1);
            vtkIdType newPtId2 = points->InsertNextPoint(pt2);

            // 创建线单元
            vtkNew<vtkLine> line;
            line->GetPointIds()->SetId(0, newPtId1);
            line->GetPointIds()->SetId(1, newPtId2);
            lines->InsertNextCell(line);
        }
    }

    edgePolyData->SetPoints(points);
    edgePolyData->SetLines(lines);

    return edgePolyData;
}
