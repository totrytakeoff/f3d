#include "vtkF3DImguiActor.h"

#include "F3DBillOfMaterials.h"
#include "F3DStyle.h"
#include "vtkF3DRenderer.h"
#include "vtkF3DUserEvents.h"

#include <vtkOpenGLRenderWindow.h>
#include <vtkOutputWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRendererCollection.h>

#include <imgui.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
constexpr const char* MissingCell = "—";
constexpr const char* MaterialPrefix = "solidworks materials|";

char FoldAscii(unsigned char c)
{
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
}

std::string DisplayMaterial(const std::string& material)
{
  const std::size_t prefixLength = sizeof("solidworks materials|") - 1;
  if (material.size() >= prefixLength)
  {
    bool matches = true;
    for (std::size_t i = 0; i < prefixLength; ++i)
    {
      if (FoldAscii(static_cast<unsigned char>(material[i])) != MaterialPrefix[i])
      {
        matches = false;
        break;
      }
    }
    if (matches)
    {
      std::size_t start = prefixLength;
      while (start < material.size() && material[start] == ' ')
      {
        ++start;
      }
      if (start < material.size())
      {
        return material.substr(start);
      }
    }
  }
  return material;
}

std::string FlatDisplayName(const F3DBillOfMaterials::Row& row)
{
  if (!row.Filename.empty())
  {
    return row.Filename;
  }
  return row.Name;
}

std::string TreeDisplayName(const F3DBillOfMaterials::Row& row)
{
  const int depth = std::max(0, std::min(row.Depth, 24));
  std::string text(static_cast<std::size_t>(depth) * 2, ' ');
  if (row.IsAssembly)
  {
    text += "装配 ";
  }
  text += row.Name;
  return text;
}

std::string LowerAscii(std::string value)
{
  for (char& c : value)
  {
    c = FoldAscii(static_cast<unsigned char>(c));
  }
  return value;
}

bool ContainsFolded(const std::string& haystack, const std::string& needleLower)
{
  if (needleLower.empty())
  {
    return true;
  }
  if (haystack.size() < needleLower.size())
  {
    return false;
  }
  for (std::size_t i = 0; i + needleLower.size() <= haystack.size(); ++i)
  {
    std::size_t j = 0;
    for (; j < needleLower.size(); ++j)
    {
      if (FoldAscii(static_cast<unsigned char>(haystack[i + j])) != needleLower[j])
      {
        break;
      }
    }
    if (j == needleLower.size())
    {
      return true;
    }
  }
  return false;
}

std::string FormatDensity(double value)
{
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  if (result.ec == std::errc())
  {
    return std::string(buffer, result.ptr);
  }
  std::ostringstream stream;
  stream << std::setprecision(17) << value;
  return stream.str();
}

std::string StatusLabel(const std::string& status)
{
  if (status == "ok")
  {
    return "正常";
  }
  if (status == "material_unknown")
  {
    return "材料缺失";
  }
  if (status == "geometry_missing")
  {
    return "几何缺失";
  }
  if (status == "reference_missing")
  {
    return "引用缺失";
  }
  if (status == "ambiguous_reference")
  {
    return "引用歧义";
  }
  if (status == "identity_unverified")
  {
    return "身份未验证";
  }
  return status;
}

bool GetStatusColor(const std::string& status, ImVec4& color)
{
  if (status == "ok")
  {
    return false;
  }
  if (status == "reference_missing" || status == "ambiguous_reference")
  {
    color = ImVec4(1.0f, 0.45f, 0.35f, 1.0f);
  }
  else
  {
    color = ImVec4(1.0f, 0.68f, 0.32f, 1.0f);
  }
  return true;
}
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderBillOfMaterials(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren || !ren->GetBOMPanelVisible())
  {
    return;
  }

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  constexpr float margin = F3DStyle::GetDefaultMargin();
  const float viewportWidth = viewport->WorkSize.x;
  const int toolbarRows = viewportWidth >= 700.0f ? 1 : (viewportWidth >= 260.0f ? 2 : 0);
  const float topOffset = 46.0f + (toolbarRows > 1 ? ImGui::GetFrameHeightWithSpacing() : 0.0f);
  const float maxWidth = std::max(240.0f, viewportWidth - 2.0f * margin);
  const float maxHeight = std::max(140.0f, viewport->WorkSize.y - margin - topOffset);
  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + topOffset),
    ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowSizeConstraints(
    ImVec2(std::min(300.0f, maxWidth), std::min(220.0f, maxHeight)), ImVec2(maxWidth, maxHeight));
  ImGui::SetNextWindowSize(
    ImVec2(std::min(1000.0f, maxWidth), std::min(560.0f, maxHeight)), ImGuiCond_FirstUseEver);

  bool open = true;
  if (ImGui::Begin("物料清单###BillOfMaterials", &open, ImGuiWindowFlags_NoSavedSettings))
  {
    std::string error;
    const F3DBillOfMaterials::Document* document = ren->GetBillOfMaterials(error);
    bool exportFailed = false;
    const std::string& exportStatus = ren->GetBOMExportStatus(exportFailed);
    const auto renderExportStatus = [&]()
    {
      if (!exportStatus.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text,
          exportFailed ? ImVec4(1.0f, 0.45f, 0.35f, 1.0f) : ImVec4(0.5f, 0.9f, 0.55f, 1.0f));
        ImGui::TextWrapped("%s", exportStatus.c_str());
        ImGui::PopStyleColor();
      }
    };

    if (!document)
    {
      this->BOMSearch[0] = '\0';
      this->BOMCacheSearch.clear();
      this->BOMCacheInitialized = false;
      this->BOMVisibleRows.clear();
      ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.4f, 1.0f), "无法显示物料清单");
      ImGui::TextWrapped("%s", error.empty() ? "没有可用的物料清单" : error.c_str());
      ImGui::TextWrapped("请打开含可见组件的 SolidWorks 装配体（SLDASM）。");
      ImGui::TextDisabled("物料清单在打开装配体并完成转换后生成，隐藏或无法解析的组件不会计入。");
      ImGui::TextDisabled("当前没有可导出的物料清单");
      ImGui::Separator();
      renderExportStatus();
    }
    else
    {
      if (!document->Source.empty())
      {
        ImGui::TextWrapped("源装配：%s", document->Source.c_str());
      }
      else
      {
        ImGui::TextDisabled("源装配：—");
      }

      if (ImGui::RadioButton("层级", !this->BOMFlatView))
      {
        this->BOMFlatView = false;
      }
      ImGui::SameLine();
      if (ImGui::RadioButton("汇总", this->BOMFlatView))
      {
        this->BOMFlatView = true;
      }
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("汇总视图仅统计叶零件，按身份与配置合并数量");
      }

      const unsigned long long revision = ren->GetBillOfMaterialsRevision();
      const bool revisionChanged = !this->BOMCacheInitialized || this->BOMCacheRevision != revision;
      if (revisionChanged)
      {
        this->BOMSearch[0] = '\0';
        this->BOMCacheInitialized = true;
        this->BOMCacheRevision = revision;
        this->BOMStats = {};
        this->BOMWarning.clear();
        this->BOMStats.Groups = static_cast<long long>(document->Flat.size());
        for (const F3DBillOfMaterials::Row& row : document->Rows)
        {
          if (row.IsAssembly)
          {
            continue;
          }
          ++this->BOMStats.Instances;
          this->BOMStats.MissingGeometry += row.MissingGeometry;
          if (row.Status == "reference_missing")
          {
            ++this->BOMStats.ReferenceMissing;
          }
          else if (row.Status == "ambiguous_reference")
          {
            ++this->BOMStats.AmbiguousReference;
          }
          else if (row.Status == "geometry_missing")
          {
            ++this->BOMStats.GeometryMissing;
          }
          else if (row.Status == "material_unknown")
          {
            ++this->BOMStats.MaterialUnknown;
          }
          else if (row.Status == "identity_unverified")
          {
            ++this->BOMStats.IdentityUnverified;
          }
        }
        const auto appendWarning = [&](long long count, const char* label)
        {
          if (count <= 0)
          {
            return;
          }
          if (!this->BOMWarning.empty())
          {
            this->BOMWarning += " · ";
          }
          this->BOMWarning += label;
          this->BOMWarning += std::to_string(count);
          this->BOMWarning += " 件";
        };
        appendWarning(this->BOMStats.ReferenceMissing, "引用缺失 ");
        appendWarning(this->BOMStats.AmbiguousReference, "引用歧义 ");
        appendWarning(this->BOMStats.GeometryMissing, "几何缺失 ");
        appendWarning(this->BOMStats.MaterialUnknown, "材料缺失 ");
        appendWarning(this->BOMStats.IdentityUnverified, "身份未验证 ");
      }
      const bool viewChanged = revisionChanged || this->BOMCacheFlat != this->BOMFlatView;
      if (viewChanged)
      {
        this->BOMCacheFlat = this->BOMFlatView;
      }

      ImGui::Text("实例数：%lld 件   分组数：%lld   缺几何：%lld 件", this->BOMStats.Instances,
        this->BOMStats.Groups, this->BOMStats.MissingGeometry);
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("实例数统计层级清单中的叶零件实例数（件）；分组数始终为汇总分组数；"
                          "缺几何为缺少已提取几何的实例数（件）；均不随视图切换变化");
      }
      if (!this->BOMWarning.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.32f, 1.0f));
        ImGui::TextWrapped("%s", this->BOMWarning.c_str());
        ImGui::PopStyleColor();
      }
      ImGui::TextDisabled("范围：仅覆盖已解析的可见组件，不含隐藏或未解析项。");

      ImGui::Separator();
      ImGui::SetNextItemWidth(-72.0f);
      const bool searchEdited = ImGui::InputTextWithHint("##bom_search",
        "搜索名称 / 文件 / 配置 / 材料", this->BOMSearch, IM_ARRAYSIZE(this->BOMSearch));
      ImGui::SameLine();
      ImGui::BeginDisabled(this->BOMSearch[0] == '\0');
      bool clearSearch = false;
      if (ImGui::SmallButton("清空"))
      {
        this->BOMSearch[0] = '\0';
        clearSearch = true;
      }
      ImGui::EndDisabled();

      const std::vector<F3DBillOfMaterials::Row>& rows =
        this->BOMFlatView ? document->Flat : document->Rows;
      const std::string searchText(this->BOMSearch);
      if (viewChanged || searchEdited || clearSearch || this->BOMCacheSearch != searchText)
      {
        const std::string needle = LowerAscii(searchText);
        this->BOMVisibleRows.clear();
        this->BOMVisibleRows.reserve(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
          const F3DBillOfMaterials::Row& row = rows[i];
          if (needle.empty() || ContainsFolded(row.Name, needle) ||
            ContainsFolded(row.Filename, needle) || ContainsFolded(row.Configuration, needle) ||
            (row.HasMaterial && ContainsFolded(row.Material, needle)))
          {
            this->BOMVisibleRows.push_back(static_cast<int>(i));
          }
        }
        this->BOMCacheSearch = searchText;
      }

      const std::size_t filteredCount = this->BOMVisibleRows.size();
      if (!rows.empty())
      {
        ImGui::TextDisabled("显示 %zu / %zu 行", filteredCount, rows.size());
        if (ImGui::Button("导出完整 CSV"))
        {
          const char* command =
            this->BOMFlatView ? "bom_export_dialog flat" : "bom_export_dialog tree";
          vtkOutputWindow::GetInstance()->InvokeEvent(
            vtkF3DUserEvents::TriggerEvent, const_cast<char*>(command));
        }
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip(
            "导出当前视图的全部行（不按搜索过滤），无扩展名自动补 .csv，不覆盖已有文件");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("当前视图全部行");
      }
      renderExportStatus();

      if (rows.empty())
      {
        ImGui::TextDisabled("物料清单没有行");
      }
      else if (filteredCount == 0)
      {
        ImGui::TextDisabled("没有匹配的物料清单行");
      }
      else
      {
        const float tableHeight = ImGui::GetContentRegionAvail().y;
        if (tableHeight <= 10.0f)
        {
          ImGui::TextDisabled("请拉高面板以查看表格");
        }
        else
        {
          const bool flat = this->BOMFlatView;
          const int columnCount = flat ? 7 : 9;
          const ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_BordersOuterH | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
            ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
          if (ImGui::BeginTable("##BOMTable", columnCount, tableFlags, ImVec2(0.0f, tableHeight)))
          {
            ImGui::TableSetupScrollFreeze(0, 1);
            if (flat)
            {
              ImGui::TableSetupColumn(
                "零件 / 文件##bom_part", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            }
            else
            {
              ImGui::TableSetupColumn("层级##bom_depth", ImGuiTableColumnFlags_WidthFixed, 46.0f);
              ImGui::TableSetupColumn("名称##bom_name", ImGuiTableColumnFlags_WidthFixed, 180.0f);
              ImGui::TableSetupColumn("文件##bom_file", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            }
            ImGui::TableSetupColumn("配置##bom_config", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("数量##bom_qty", ImGuiTableColumnFlags_WidthFixed, 52.0f);
            ImGui::TableSetupColumn("缺几何##bom_missing", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("材料##bom_material", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn(
              "密度 (kg/m³)##bom_density", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("状态##bom_status", ImGuiTableColumnFlags_WidthFixed, 92.0f);
            ImGui::TableHeadersRow();

            const auto drawCell =
              [](const std::string& displayText, const std::string& tooltipText, bool alwaysTooltip)
            {
              std::string shown = displayText;
              for (char& c : shown)
              {
                if (c == '\n' || c == '\r' || c == '\t')
                {
                  c = ' ';
                }
              }
              if (shown.empty())
              {
                shown = MissingCell;
              }
              const float cellWidth = ImGui::GetContentRegionAvail().x;
              ImGui::TextUnformatted(shown.c_str());
              if (!tooltipText.empty() && ImGui::IsItemHovered())
              {
                const bool multiline = tooltipText.find('\n') != std::string::npos ||
                  tooltipText.find('\r') != std::string::npos;
                if (alwaysTooltip || multiline || ImGui::CalcTextSize(shown.c_str()).x > cellWidth)
                {
                  ImGui::SetTooltip("%s", tooltipText.c_str());
                }
              }
            };

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(filteredCount));
            while (clipper.Step())
            {
              for (int displayIndex = clipper.DisplayStart; displayIndex < clipper.DisplayEnd;
                ++displayIndex)
              {
                const int rowIndex = this->BOMVisibleRows[static_cast<std::size_t>(displayIndex)];
                const F3DBillOfMaterials::Row& row = rows[static_cast<std::size_t>(rowIndex)];
                ImGui::TableNextRow();
                ImGui::PushID(rowIndex);
                if (flat)
                {
                  ImGui::TableNextColumn();
                  const std::string label = FlatDisplayName(row);
                  drawCell(label, row.Path.empty() ? label : row.Path, true);
                }
                else
                {
                  ImGui::TableNextColumn();
                  const std::string depth = std::to_string(row.Depth);
                  drawCell(depth, depth, false);
                  ImGui::TableNextColumn();
                  if (row.IsAssembly)
                  {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.78f, 1.0f, 1.0f));
                  }
                  drawCell(TreeDisplayName(row), row.Path.empty() ? row.Name : row.Path, true);
                  if (row.IsAssembly)
                  {
                    ImGui::PopStyleColor();
                  }
                  ImGui::TableNextColumn();
                  drawCell(row.Filename, row.Path.empty() ? row.Filename : row.Path, true);
                }
                ImGui::TableNextColumn();
                drawCell(row.Configuration, row.Configuration, false);
                ImGui::TableNextColumn();
                const std::string quantity = std::to_string(row.Quantity);
                drawCell(quantity, quantity, false);
                ImGui::TableNextColumn();
                const std::string missing = std::to_string(row.MissingGeometry);
                drawCell(missing, missing, false);
                ImGui::TableNextColumn();
                const std::string fullMaterial = row.HasMaterial ? row.Material : std::string();
                const std::string shownMaterial =
                  row.HasMaterial ? DisplayMaterial(row.Material) : std::string();
                drawCell(shownMaterial, fullMaterial, shownMaterial != fullMaterial);
                ImGui::TableNextColumn();
                const std::string density =
                  row.HasDensity ? FormatDensity(row.Density) : std::string();
                drawCell(density, density, false);
                ImGui::TableNextColumn();
                ImVec4 statusColor;
                const bool colored = GetStatusColor(row.Status, statusColor);
                const std::string status = StatusLabel(row.Status);
                if (colored)
                {
                  ImGui::PushStyleColor(ImGuiCol_Text, statusColor);
                }
                drawCell(status, status, false);
                if (colored)
                {
                  ImGui::PopStyleColor();
                }
                ImGui::PopID();
              }
            }
            ImGui::EndTable();
          }
        }
      }
    }
  }
  ImGui::End();

  if (!open)
  {
    ren->SetBOMPanelVisible(false);
    if (renWin->GetInteractor())
    {
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
    }
  }
}
