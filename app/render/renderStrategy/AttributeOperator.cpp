#include "AttributeOperator.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>
#include <vtkCellCenters.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
#include <vtkDataSetAttributes.h>
#include <vtkIdTypeArray.h>
#include <vtkMapper.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>

namespace {
constexpr Index kMaxEdgeSamples = 1000;

//! @brief 首次请求时计算单元中心，后续向量渲染直接复用缓存
vtkPolyData* ensureCellCenters(vtkDataSet& data, vtkSmartPointer<vtkPolyData>& cache)
{
    if (!cache) {
        vtkNew<vtkCellCenters> centers;
        centers->SetInputData(&data);
        centers->Update();

        // vtkSmartPointer 持有输出对象，局部 filter 析构后缓存仍然有效。
        cache = centers->GetOutput();
    }
    return cache.GetPointer();
}

double distanceBetweenPoints(vtkPoints& points, Index point_id_a, Index point_id_b)
{
    double a[3] {};
    double b[3] {};
    points.GetPoint(point_id_a, a);
    points.GetPoint(point_id_b, b);

    const double dx = a[0] - b[0];
    const double dy = a[1] - b[1];
    const double dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// 计算用于 glyph 默认尺寸的典型边长；边很多时用固定上限做均匀采样。
double averageEdgeLength(vtkPoints& points, const std::vector<Index>& edge_cells)
{
    const Index edge_count = static_cast<Index>(edge_cells.size() / 2);
    if (edge_count <= 0)
        return 0.0;

    const Index sample_count = std::min(edge_count, kMaxEdgeSamples);

    double total_length = 0.0;
    Index valid_count = 0;
    for (Index sample_index = 0; sample_index < sample_count && valid_count < kMaxEdgeSamples; ++sample_index) {
        const Index edge_index = sample_index * edge_count / sample_count;
        const Index point_id_a = edge_cells[edge_index * 2];
        const Index point_id_b = edge_cells[edge_index * 2 + 1];
        if (point_id_a < 0 || point_id_b < 0)
            continue;
        if (point_id_a >= points.GetNumberOfPoints() || point_id_b >= points.GetNumberOfPoints())
            continue;

        const double length = distanceBetweenPoints(points, point_id_a, point_id_b);
        if (length <= 0.0)
            continue;

        total_length += length;
        ++valid_count;
    }

    return valid_count > 0 ? total_length / valid_count : 0.0;
}

// 没有显式边数据时，从面片相邻顶点中均匀采样，估算典型边长。
double averageFaceEdgeLength(vtkPoints& points, const std::vector<Index>& face_cells, const std::vector<Index>& face_offsets)
{
    const Index face_count = static_cast<Index>(face_offsets.size()) - 1;
    if (face_count <= 0 || face_cells.empty())
        return 0.0;

    const Index total_face_edges = static_cast<Index>(face_cells.size());
    const Index sample_count = std::min(total_face_edges, kMaxEdgeSamples);
    const Index sample_step = std::max<Index>(1, total_face_edges / sample_count);

    double total_length = 0.0;
    Index valid_count = 0;
    Index visited_edge_count = 0;

    // 按固定步长跳采面边；这里只估算典型边长，不需要精确遍历全部边。
    for (Index face_index = 0; face_index < face_count && valid_count < sample_count; ++face_index) {
        const Index begin = face_offsets[face_index];
        const Index end = face_offsets[face_index + 1];
        const Index point_count = end - begin;
        if (point_count < 2)
            continue;
        if (begin < 0 || end > total_face_edges)
            continue;

        for (Index local_index = 0; local_index < point_count && valid_count < sample_count; ++local_index) {
            if (visited_edge_count % sample_step != 0) {
                ++visited_edge_count;
                continue;
            }

            const Index current_edge_index = begin + local_index;
            const Index point_id_a = face_cells[current_edge_index];
            const Index point_id_b = face_cells[begin + ((local_index + 1) % point_count)];
            if (point_id_a < 0 || point_id_b < 0) {
                ++visited_edge_count;
                continue;
            }
            if (point_id_a >= points.GetNumberOfPoints() || point_id_b >= points.GetNumberOfPoints()) {
                ++visited_edge_count;
                continue;
            }

            const double length = distanceBetweenPoints(points, point_id_a, point_id_b);
            if (length > 0.0) {
                total_length += length;
                ++valid_count;
            }
            ++visited_edge_count;
        }
    }

    return valid_count > 0 ? total_length / valid_count : 0.0;
}

}

AttributeOperator::AttributeOperator(MeshActor* mesh_actor)
    : mesh_actor_(mesh_actor) {};

vtkPolyDataMapper* AttributeOperator::getFaceMapper() { 
    return mesh_actor_->face_mapper_; 
}

vtkPolyDataMapper* AttributeOperator::getEdgeMapper()
{
    return mesh_actor_->edge_mapper_;
}

vtkPolyDataMapper* AttributeOperator::getSolidMapper()
{
    return mesh_actor_->solid_mapper_;
}

vtkPolyDataMapper* AttributeOperator::getGlyph3DMapper() { 
    return mesh_actor_->glyph3D_mapper_; 
}

vtkActor* AttributeOperator::getGlyph3DActor() { 
    return mesh_actor_->glyph3D_actor_; 
}

vtkActor* AttributeOperator::getFaceActor()
{
    return mesh_actor_->face_actor_;
}

vtkCellData* AttributeOperator::getFaceCellData()
{ 
    return mesh_actor_->face_data_->GetCellData();
}

vtkPointData* AttributeOperator::getFacePointData()
{
    return mesh_actor_->face_data_->GetPointData();
}

vtkCellData* AttributeOperator::getEdgeCellData()
{
    return mesh_actor_->edge_data_->GetCellData();
}

vtkCellData* AttributeOperator::getSolidCellData()
{
    return mesh_actor_->solid_data_->GetCellData();
}

vtkPointData* AttributeOperator::getSolidPointData()
{
    return mesh_actor_->solid_data_->GetPointData();
}

void AttributeOperator::enableFaceAttributeOffset()
{
    auto& offset = mesh_actor_->face_attribute_offset_;
    if (!offset.active) {
        mesh_actor_->face_mapper_->GetRelativeCoincidentTopologyPolygonOffsetParameters(
            offset.factor,
            offset.units);
        offset.active = true;
    }

    // 只修改当前 face mapper 的相对偏移，避免面属性和体外表面共面时互相遮挡。
    mesh_actor_->face_mapper_->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1.0, -1.0);
}

void AttributeOperator::disableFaceAttributeOffset()
{
    auto& offset = mesh_actor_->face_attribute_offset_;
    if (!offset.active)
        return;

    mesh_actor_->face_mapper_->SetRelativeCoincidentTopologyPolygonOffsetParameters(
        offset.factor,
        offset.units);
    offset.active = false;
}

double AttributeOperator::getMeshScale() const noexcept
{
    vtkPoints* points = mesh_actor_->points_;
    const auto& model_data = mesh_actor_->model_data_;
    if (!points || !model_data)
        return 1.0;

    const double edge_scale = averageEdgeLength(*points, model_data->vtk_edge_cells_);
    if (edge_scale > 0.0)
        return edge_scale;

    const double face_edge_scale = averageFaceEdgeLength(
        *points, model_data->vtk_face_cells_, model_data->vtk_face_cells_offset_);
    if (face_edge_scale > 0.0)
        return face_edge_scale;

    return 1.0;
}

namespace {
/** @brief 按最终保留的原始单元 ID 取中心和向量，三类单元共用同一过滤路径。 */
vtkSmartPointer<vtkPolyData> filterGlyphInput(vtkDataSet& original, vtkSmartPointer<vtkPolyData>& cache,
    vtkDataSet& visible, const char* id_name, const std::string& attr_name)
{
    auto* array = original.GetCellData()->GetArray(attr_name.c_str());
    if (!array)
        return nullptr;

    // 全部隐藏时直接返回空输入，不为整份原始网格计算中心。
    auto input = vtkSmartPointer<vtkPolyData>::New();
    const auto count = visible.GetNumberOfCells();
    if (count == 0)
        return input;
    auto* ids = vtkIdTypeArray::SafeDownCast(visible.GetCellData()->GetArray(id_name));
    if (!ids || ids->GetNumberOfValues() != count)
        return input;

    auto* centers = ensureCellCenters(original, cache);
    if (!centers || !centers->GetPoints())
        return nullptr;
    auto* ghosts = visible.GetCellGhostArray();
    // 原始 ID 数组仍被共享时，单元顺序未变，可直接绑定原数组。
    if (!ghosts && ids == original.GetCellData()->GetArray(id_name)) {
        input->SetPoints(centers->GetPoints());
        input->GetPointData()->SetVectors(array);
        return input;
    }

    vtkNew<vtkPoints> points;
    points->SetDataType(centers->GetPoints()->GetDataType());
    auto vectors = vtkSmartPointer<vtkDataArray>::Take(array->NewInstance());
    vectors->SetName(array->GetName());
    vectors->SetNumberOfComponents(array->GetNumberOfComponents());
    for (vtkIdType i = 0; i < count; ++i) {
        // 退化标记属于过滤后的行，中心和向量仍按原始 ID 取值。
        if (ghosts && (ghosts->GetValue(i) & vtkDataSetAttributes::HIDDENCELL))
            continue;
        const auto id = ids->GetValue(i);
        if (id < 0 || id >= centers->GetNumberOfPoints() || id >= array->GetNumberOfTuples())
            continue;
        points->InsertNextPoint(centers->GetPoint(id));
        vectors->InsertNextTuple(id, array);
    }
    input->SetPoints(points);
    input->GetPointData()->SetVectors(vectors);
    return input;
}
} // namespace

vtkSmartPointer<vtkPolyData> AttributeOperator::getFaceGlyphInput(const std::string& attr_name)
{
    if (!mesh_actor_->visible_faces_)
        return nullptr;
    return filterGlyphInput(*mesh_actor_->face_data_, mesh_actor_->face_cell_centers_,
        *mesh_actor_->visible_faces_, "PrecessFaceIds", attr_name);
}

vtkSmartPointer<vtkPolyData> AttributeOperator::getEdgeGlyphInput(const std::string& attr_name)
{
    if (!mesh_actor_->visible_edges_)
        return nullptr;
    return filterGlyphInput(*mesh_actor_->edge_data_, mesh_actor_->edge_cell_centers_,
        *mesh_actor_->visible_edges_, "vtkOriginalCellIds", attr_name);
}

vtkSmartPointer<vtkPolyData> AttributeOperator::getPointGlyphInput(const std::string& attr_name)
{
    auto* array = getFacePointData()->GetArray(attr_name.c_str());
    if (!array || !mesh_actor_->data_snapshot_)
        return nullptr;

    const auto& data = *mesh_actor_->data_snapshot_;
    auto input = vtkSmartPointer<vtkPolyData>::New();
    auto* original = mesh_actor_->points_.GetPointer();
    const auto& mask = *data.selectable_points;
    // 纯点网格没有单元引用。其余网格共用穿透选点的原始点位图，包含保留体的内部点。
    const bool point_only = data.original_edges->GetNumberOfCells() == 0
        && data.original_faces->GetNumberOfCells() == 0 && data.original_solids->GetNumberOfCells() == 0;
    if (point_only || std::find(mask.begin(), mask.end(), 0) == mask.end()) {
        input->SetPoints(original);
        input->GetPointData()->SetVectors(array);
        return input;
    }

    vtkNew<vtkPoints> points;
    points->SetDataType(original->GetDataType());
    auto vectors = vtkSmartPointer<vtkDataArray>::Take(array->NewInstance());
    vectors->SetName(array->GetName());
    vectors->SetNumberOfComponents(array->GetNumberOfComponents());
    for (vtkIdType id = 0; id < original->GetNumberOfPoints(); ++id) {
        if (!mask[static_cast<std::size_t>(id)])
            continue;
        points->InsertNextPoint(original->GetPoint(id));
        vectors->InsertNextTuple(id, array);
    }
    input->SetPoints(points);
    input->GetPointData()->SetVectors(vectors);
    return input;
}

vtkSmartPointer<vtkPolyData> AttributeOperator::getSolidGlyphInput(const std::string& attr_name)
{
    if (!mesh_actor_->data_snapshot_)
        return nullptr;
    return filterGlyphInput(*mesh_actor_->solid_data_, mesh_actor_->solid_cell_centers_,
        *mesh_actor_->data_snapshot_->clipped_solids, "vtkOriginalCellIds", attr_name);
}
