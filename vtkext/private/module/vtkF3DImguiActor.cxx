#include "vtkF3DImguiActor.h"

#include <iomanip>
#include <sstream>
#include <tuple>

#include "F3DDefaultLogo.h"
#include "F3DFontBuffer.h"
#include "F3DLocalization.h"
#include "F3DStyle.h"
#include "F3DUtils.h"
#include "vtkF3DImguiConsole.h"
#include "vtkF3DImguiFS.h"
#include "vtkF3DImguiVS.h"
#include "vtkF3DMetaImporter.h"
#include "vtkF3DRenderer.h"
#include "vtkF3DUserEvents.h"

#include <vtkCallbackCommand.h>
#include <vtkCommand.h>
#include <vtkDataAssembly.h>
#include <vtkDataAssemblyVisitor.h>
#include <vtkImageData.h>
#include <vtkObjectFactory.h>
#include <vtkOpenGLBufferObject.h>
#include <vtkOpenGLRenderWindow.h>
#include <vtkOpenGLShaderCache.h>
#include <vtkOpenGLState.h>
#include <vtkOpenGLVertexArrayObject.h>
#include <vtkPNGReader.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkShader.h>
#include <vtkShaderProgram.h>
#include <vtkSmartPointer.h>
#include <vtkTextureObject.h>
#include <vtkVersion.h>
#include <vtk_glad.h>

#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251016)
#include <vtkMemoryResourceStream.h>
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>

namespace
{
constexpr float LOGO_DISPLAY_WIDTH = 256.f;
constexpr float LOGO_DISPLAY_HEIGHT = 256.f;
constexpr float DROPZONE_LOGO_TEXT_PADDING = 20.f;
constexpr float DROPZONE_MARGIN = 0.5f;
constexpr float DROPZONE_PADDING_X = 5.0f;
constexpr float DROPZONE_PADDING_Y = 2.0f;

const inline ImVec4 ColorToImVec4(const std::array<double, 3>& color)
{
  return ImVec4{ static_cast<float>(color[0]), static_cast<float>(color[1]),
    static_cast<float>(color[2]), 1.0f };
}

static std::vector<std::string> SplitBindings(const std::string& s, const char delim)
{
  std::vector<std::string> result;
  std::stringstream ss(s);
  std::string item;

  while (std::getline(ss, item, delim))
  {
    result.push_back(item);
  }

  return result;
}

/**
 * Visitor used to traverse a full tree (one per importer).
 * It will take care of rendering the tree with imgui.
 * If a checkbox is toggled, it triggers another traversal of a subtree to change the internal
 * state.
 */
class vtkF3DRenderDataAssemblyVisitor : public vtkDataAssemblyVisitor
{
public:
  static vtkF3DRenderDataAssemblyVisitor* New();
  vtkTypeMacro(vtkF3DRenderDataAssemblyVisitor, vtkDataAssemblyVisitor);

  void SetRenderWindow(vtkOpenGLRenderWindow* renWin)
  {
    this->RenderWindow = renWin;
  }

  void SetMetaImporter(vtkF3DMetaImporter* importer)
  {
    this->MetaImporter = importer;
  }

  void SetImporterIndex(int index)
  {
    this->ImporterId = index;
  }

  void SetMatches(std::shared_ptr<const std::set<int>> matches)
  {
    this->Matches = std::move(matches);
  }

  void SetScrollTarget(int importerId, int nodeId)
  {
    this->ScrollImporterId = importerId;
    this->ScrollNodeId = nodeId;
  }

  void SetSelectionFromTreeFlag(bool* flag)
  {
    this->SelectionFromTree = flag;
  }

protected:
  void EndSubTree(int vtkNotUsed(nodeid)) override
  {
    ImGui::TreePop();
  }

  bool GetTraverseSubtree(int vtkNotUsed(nodeid)) override
  {
    return this->CurrentNodeOpened;
  }

  void Visit(int nodeid) override
  {
    if (this->Matches && this->Matches->find(nodeid) == this->Matches->end())
    {
      this->CurrentNodeOpened = false;
      return;
    }

    int flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DrawLinesToNodes;

    if (!this->GetAssembly()->GetAttributeOrDefault(nodeid, "f3d_collapsed", 0))
    {
      flags |= ImGuiTreeNodeFlags_DefaultOpen;
    }

    if (this->GetAssembly()->GetNumberOfChildren(nodeid) == 0)
    {
      flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;
    }

    // this is only used internally by imgui, it must be unique
    const int uuid = (this->ImporterId << 16) + nodeid;

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    this->CurrentNodeOpened = ImGui::TreeNodeEx(("##tree_" + std::to_string(uuid)).c_str(), flags);

    ImGui::SameLine();

    // get the current visibility state
    bool visible = (this->GetAssembly()->GetAttributeOrDefault(nodeid, "f3d_visible", 1) != 0);

    int selectedImporter = -1;
    int selectedNode = -1;
    this->MetaImporter->GetSelectedNode(selectedImporter, selectedNode);
    bool selected = this->MetaImporter->IsNodeSelected(this->ImporterId, nodeid);
    bool selectedThroughCollapsedRow = false;
    if (!selected && !this->CurrentNodeOpened)
    {
      for (const auto& [selImp, selNode] : this->MetaImporter->GetSelectedNodes())
      {
        if (selImp == this->ImporterId && selNode >= 0 && this->IsAncestorOf(nodeid, selNode))
        {
          // A selected node is hidden below a collapsed row: highlight the row
          // that stands for it so a pick in the 3D view still shows up in the tree.
          selected = true;
          selectedThroughCollapsedRow = true;
          break;
        }
      }
    }

    ImGui::PushID(uuid);
    if (ImGui::Checkbox("##visible", &visible))
    {
      // if the checkbox is toggled, the whole subtree is updated
      this->MetaImporter->SetAssemblyNodeVisibility(this->ImporterId, nodeid, visible);

      this->RenderWindow->GetInteractor()->InvokeEvent(
        vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
    }

    ImGui::SameLine(0.0f, 2.0f);
    if (selected)
    {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.1f, 1.0f));
    }

    if (ImGui::Selectable(
          F3DLocalization::ModelLabel(vtkF3DMetaImporter::GetNodeLabel(this->GetAssembly(), nodeid))
            .c_str(),
          selected, ImGuiSelectableFlags_AllowDoubleClick))
    {
      if (this->SelectionFromTree)
      {
        *this->SelectionFromTree = true;
      }
      const bool ctrlHeld = ImGui::GetIO().KeyCtrl;
      if (ctrlHeld)
      {
        this->MetaImporter->ToggleSelectedNode(this->ImporterId, nodeid);
      }
      else
      {
        this->MetaImporter->SetSelectedNode(this->ImporterId, nodeid);
      }

      vtkF3DRenderer* renderer =
        vtkF3DRenderer::SafeDownCast(this->RenderWindow->GetRenderers()->GetFirstRenderer());
      if (renderer)
      {
        renderer->UpdateSelection(false);
      }

      // double-click isolates the selected subtree, double-click again restores pre-isolate state
      if (!ctrlHeld && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
      {
        this->MetaImporter->ToggleIsolateSelection();
        this->RenderWindow->GetInteractor()->InvokeEvent(
          vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
      }
    }

    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
      if (!this->MetaImporter->IsNodeSelected(this->ImporterId, nodeid))
      {
        this->MetaImporter->SetSelectedNode(this->ImporterId, nodeid);
      }
      vtkF3DRenderer* renderer =
        vtkF3DRenderer::SafeDownCast(this->RenderWindow->GetRenderers()->GetFirstRenderer());
      if (renderer)
      {
        renderer->UpdateSelection(false);
        renderer->RequestContextMenu();
      }
    }

    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip(
        "单击：选中高亮（按 F 或右键可特写聚焦）\nCtrl+单击：多选零件\n双击：孤立显示／恢复隔离前\n右键：零件操作菜单\n复选框：显示／隐藏该零件及子件");
    }

    if (this->ImporterId == this->ScrollImporterId &&
      (nodeid == this->ScrollNodeId || selectedThroughCollapsedRow))
    {
      // Reveal rows that were selected from the 3D view.
      ImGui::SetScrollHereY(0.5f);
    }

    if (selected)
    {
      ImGui::PopStyleColor();
    }

    ImGui::PopID();
    ImGui::PopStyleVar();
  }

private:
  bool IsAncestorOf(int ancestorId, int nodeId)
  {
    for (int cur = this->GetAssembly()->GetParent(nodeId); cur >= 0;
         cur = this->GetAssembly()->GetParent(cur))
    {
      if (cur == ancestorId)
      {
        return true;
      }
    }
    return false;
  }

  std::shared_ptr<const std::set<int>> Matches;
  bool CurrentNodeOpened = true;
  vtkOpenGLRenderWindow* RenderWindow = nullptr;
  vtkF3DMetaImporter* MetaImporter = nullptr;
  int ImporterId = -1;
  int ScrollImporterId = -1;
  int ScrollNodeId = -1;
  bool* SelectionFromTree = nullptr;
};
vtkStandardNewMacro(vtkF3DRenderDataAssemblyVisitor);

}

struct vtkF3DImguiActor::Internals
{

  void Initialize(vtkOpenGLRenderWindow* renWin)
  {
    if (this->VertexBuffer == nullptr)
    {
      // Update the maximum texture size for the renderer
      ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
      platformIO.Renderer_TextureMaxWidth = platformIO.Renderer_TextureMaxHeight =
        vtkTextureObject::GetMaximumTextureSize(renWin);

      // Create VBO
      this->VertexBuffer = vtkSmartPointer<vtkOpenGLBufferObject>::New();

      // Load embedded PNG icon into texture
      vtkNew<vtkPNGReader> iconReader;
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 20251016)
      vtkNew<vtkMemoryResourceStream> stream;
      stream->SetBuffer(F3DDefaultLogo, sizeof(F3DDefaultLogo));
      iconReader->SetStream(stream);
#else
      iconReader->SetMemoryBuffer(F3DDefaultLogo);
      iconReader->SetMemoryBufferLength(sizeof(F3DDefaultLogo));
#endif
      iconReader->Update();

      vtkImageData* imageData = iconReader->GetOutput();
      const int* dims = imageData->GetDimensions();

      unsigned char* logoPixels = static_cast<unsigned char*>(imageData->GetScalarPointer());
      if (logoPixels)
      {
        this->LogoTexture = vtkSmartPointer<vtkTextureObject>::New();
        this->LogoTexture->SetContext(renWin);
        this->LogoTexture->Create2DFromRaw(dims[0], dims[1], 4, VTK_UNSIGNED_CHAR, logoPixels);
      }

      this->VertexBuffer->SetUsage(vtkOpenGLBufferObject::StreamDraw);
      this->VertexBuffer->GenerateBuffer(vtkOpenGLBufferObject::ArrayBuffer);

      // Create IBO
      this->IndexBuffer = vtkSmartPointer<vtkOpenGLBufferObject>::New();
      this->IndexBuffer->SetUsage(vtkOpenGLBufferObject::StreamDraw);
      this->IndexBuffer->GenerateBuffer(vtkOpenGLBufferObject::ElementArrayBuffer);

      // Create shader program
      const std::string emptyGeom; // no geometry shader
      this->Program = renWin->GetShaderCache()->ReadyShaderProgram(
        vtkF3DImguiVS, vtkF3DImguiFS, emptyGeom.c_str());

      // Create VAO
      this->VertexArray = vtkSmartPointer<vtkOpenGLVertexArrayObject>::New();
      this->VertexArray->Bind();
      this->VertexArray->AddAttributeArray(
        this->Program, this->VertexBuffer, "Position", 0, sizeof(ImDrawVert), VTK_FLOAT, 2, false);
      this->VertexArray->AddAttributeArray(
        this->Program, this->VertexBuffer, "UV", 8, sizeof(ImDrawVert), VTK_FLOAT, 2, false);
      this->VertexArray->AddAttributeArray(this->Program, this->VertexBuffer, "Color", 16,
        sizeof(ImDrawVert), VTK_UNSIGNED_CHAR, 4, true);
    }
  }

  void Release(vtkOpenGLRenderWindow* renWin)
  {
    if (ImGui::GetCurrentContext() != nullptr)
    {
      ImGuiIO& io = ImGui::GetIO();

      if (this->LogoTexture)
      {
        this->LogoTexture->ReleaseGraphicsResources(renWin);
        this->LogoTexture = nullptr;
      }
      if (this->VertexBuffer)
      {
        this->VertexBuffer = nullptr;
      }

      if (this->IndexBuffer)
      {
        this->IndexBuffer = nullptr;
      }

      if (this->Program)
      {
        this->Program->ReleaseGraphicsResources(renWin);
        this->Program = nullptr;
      }

      // Destroy all textures
      for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
      {
        if (tex->RefCount == 1)
        {
          tex->SetStatus(ImTextureStatus_WantDestroy);
          this->UpdateTexture(renWin, tex);
        }
      }

      io.Fonts->Clear();

      io.BackendPlatformName = io.BackendRendererName = nullptr;
      ImGui::DestroyContext();
    }
  }

  void UpdateTexture(vtkOpenGLRenderWindow* renWin, ImTextureData* tex)
  {
    if (tex->Status == ImTextureStatus_WantCreate)
    {
      vtkTextureObject* textureObject = vtkTextureObject::New();
      textureObject->SetContext(renWin);
      textureObject->Create2DFromRaw(
        tex->Width, tex->Height, 4, VTK_UNSIGNED_CHAR, tex->GetPixels());

      tex->SetTexID(reinterpret_cast<ImTextureID>(textureObject));
      tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantUpdates)
    {
      vtkTextureObject* textureObject = reinterpret_cast<vtkTextureObject*>(tex->GetTexID());
      textureObject->Bind();

      vtkOpenGLState* ostate = renWin->GetState();
      ostate->vtkglPixelStorei(GL_UNPACK_ROW_LENGTH, tex->Width); // stride

      for (const ImTextureRect& r : tex->Updates)
      {
        ostate->vtkglPixelStorei(GL_UNPACK_SKIP_PIXELS, r.x);
        ostate->vtkglPixelStorei(GL_UNPACK_SKIP_ROWS, r.y);

        glTexSubImage2D(
          GL_TEXTURE_2D, 0, r.x, r.y, r.w, r.h, GL_RGBA, GL_UNSIGNED_BYTE, tex->GetPixels());
      }

      ostate->vtkglPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
      ostate->vtkglPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
      ostate->vtkglPixelStorei(GL_UNPACK_SKIP_ROWS, 0);

      tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantDestroy)
    {
      vtkTextureObject* textureObject = reinterpret_cast<vtkTextureObject*>(tex->GetTexID());
      textureObject->Delete();
      tex->SetTexID(ImTextureID_Invalid);
      tex->SetStatus(ImTextureStatus_Destroyed);
    }
  }

  void RenderDrawData(vtkOpenGLRenderWindow* renWin, ImDrawData* drawData)
  {
    vtkOpenGLState* state = renWin->GetState();

    const vtkOpenGLState::ScopedglScissor save_scissorbox(state);
    const vtkOpenGLState::ScopedglBlendFuncSeparate save_blendfunc(state);
    const vtkOpenGLState::ScopedglEnableDisable save_blend(state, GL_BLEND);
    const vtkOpenGLState::ScopedglEnableDisable save_cull(state, GL_CULL_FACE);
    const vtkOpenGLState::ScopedglEnableDisable save_depth(state, GL_DEPTH_TEST);
    const vtkOpenGLState::ScopedglEnableDisable save_stencil(state, GL_STENCIL_TEST);
    const vtkOpenGLState::ScopedglEnableDisable save_scissor(state, GL_SCISSOR_TEST);

    // Change require OpenGL state for proper rendering
    state->vtkglEnable(GL_BLEND);
    state->vtkglBlendEquation(GL_FUNC_ADD);
    state->vtkglBlendFuncSeparate(
      GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    state->vtkglDisable(GL_CULL_FACE);
    state->vtkglDisable(GL_DEPTH_TEST);
    state->vtkglDisable(GL_STENCIL_TEST);
    state->vtkglEnable(GL_SCISSOR_TEST);

    if (drawData->Textures != nullptr)
    {
      for (ImTextureData* tex : *drawData->Textures)
      {
        this->UpdateTexture(renWin, tex);
      }
    }

    renWin->GetShaderCache()->ReadyShaderProgram(this->Program);

    // Set scale/shift (Y is inverted in OpenGL)
    float scale[2], shift[2];
    scale[0] = 2.f / drawData->DisplaySize.x;
    scale[1] = -2.f / drawData->DisplaySize.y;
    shift[0] = -(2.f * drawData->DisplayPos.x + drawData->DisplaySize.x) / drawData->DisplaySize.x;
    shift[1] = (2.f * drawData->DisplayPos.y + drawData->DisplaySize.y) / drawData->DisplaySize.y;

    // Render the UI
    this->VertexArray->Bind();
    this->VertexBuffer->Bind();
    this->IndexBuffer->Bind();

    const ImVec2 clipOff = drawData->DisplayPos;
    const ImVec2 clipScale = drawData->FramebufferScale;

    for (int n = 0; n < drawData->CmdListsCount; n++)
    {
      const ImDrawList* cmdList = drawData->CmdLists[n];

      this->VertexBuffer->Upload(
        cmdList->VtxBuffer.Data, cmdList->VtxBuffer.Size, vtkOpenGLBufferObject::ArrayBuffer);
      this->IndexBuffer->Upload(cmdList->IdxBuffer.Data, cmdList->IdxBuffer.Size,
        vtkOpenGLBufferObject::ElementArrayBuffer);

      for (int iCmd = 0; iCmd < cmdList->CmdBuffer.Size; iCmd++)
      {
        const ImDrawCmd* cmd = &cmdList->CmdBuffer[iCmd];

        // Activate texture and set uniforms per draw command:
        vtkTextureObject* texObj = reinterpret_cast<vtkTextureObject*>(cmd->GetTexID());
        texObj->Activate();
        this->Program->SetUniform2f("Scale", scale);
        this->Program->SetUniform2f("Shift", shift);
        this->Program->SetUniformi("Texture", texObj->GetTextureUnit());

        // Project scissor/clipping rectangles into framebuffer space
        const ImVec2 clipMin(
          (cmd->ClipRect.x - clipOff.x) * clipScale.x, (cmd->ClipRect.y - clipOff.y) * clipScale.y);
        const ImVec2 clipMax(
          (cmd->ClipRect.z - clipOff.x) * clipScale.x, (cmd->ClipRect.w - clipOff.y) * clipScale.y);
        if (clipMax.x > clipMin.x && clipMax.y > clipMin.y)
        {
          // Apply scissor/clipping rectangle (Y is inverted in OpenGL)
          const float fbHeight = drawData->DisplaySize.y * drawData->FramebufferScale.y;
          state->vtkglScissor(static_cast<GLint>(clipMin.x),
            static_cast<GLint>(fbHeight - clipMax.y), static_cast<GLsizei>(clipMax.x - clipMin.x),
            static_cast<GLsizei>(clipMax.y - clipMin.y));

          glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(cmd->ElemCount),
            sizeof(ImDrawIdx) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
            reinterpret_cast<void*>(cmd->IdxOffset * sizeof(ImDrawIdx)));
        }
      }
    }

    this->VertexArray->Release();
    this->VertexBuffer->Release();
    this->IndexBuffer->Release();

    this->LogoTexture->Deactivate();
  }

  vtkSmartPointer<vtkOpenGLVertexArrayObject> VertexArray;
  vtkSmartPointer<vtkOpenGLBufferObject> VertexBuffer;
  vtkSmartPointer<vtkOpenGLBufferObject> IndexBuffer;
  vtkSmartPointer<vtkShaderProgram> Program;
  vtkSmartPointer<vtkTextureObject> LogoTexture;

  enum class SearchMode : std::uint8_t
  {
    Description,
    Keybind
  };

  std::array<char, 256> SearchFilter = {};
  int LastSelectedImporter = -1;
  int LastSelectedNode = -1;
  SearchMode CurrentSearchMode = SearchMode::Description;
  bool SearchFocusRequested = false;
  float CheatSheetWidth = 0.f;
  std::map<std::string, ImFont*> ExtraFonts;
  std::string ClipboardText;
  bool ScrollToSelection = false;
  bool SelectionFromTree = false;

  struct SectionMeasurementViewState
  {
    int Plane = 1;
    bool Attempted = false;
    bool HasResult = false;
    vtkF3DRenderer::SectionMeasurementResult Result;
    std::string Error;
    vtkF3DRenderer::SectionMeasurementSignature Signature;
  };
  SectionMeasurementViewState SectionMeasurement;
};

namespace
{
void SetupNextWindow(std::optional<ImVec2> position, std::optional<ImVec2> size)
{
  if (size.has_value())
  {
    // it's super important to set the size of the window manually
    // otherwise ImGui skip a frame for computing the size resulting in
    // no UI when doing offscreen rendering
    ImGui::SetNextWindowSize(size.value());
  }

  if (position.has_value())
  {
    ImGui::SetNextWindowPos(position.value());
  }
}

// Painted thickness of the progress bar itself, independent of font scale.
constexpr float PROGRESS_BAR_THICKNESS = 5.f;

// Unscaled reach of the pointer around the bar: sizes the click/drag row and the
// distance at which the tooltip snaps to a key frame.
constexpr float PROGRESS_BAR_GRAB_RADIUS = 6.f;

std::string FormatSpeedFactor(double speedFactor)
{
  std::ostringstream oss;
  oss << std::noshowpoint << speedFactor;
  return oss.str();
}

// Vertical layout of the animation progress bar window: just the bar row in
// "default" mode, plus a text row above it in "advanced" mode.
struct ProgressBarLayout
{
  float barRowHeight; ///< Height of the click/drag target row containing the bar
  float windowHeight; ///< Total height of the ImGui window
  float padding;      ///< Space above the text row and between it and the bar
};

ProgressBarLayout ComputeProgressBarLayout(double fontScale, bool advanced, float lineHeight)
{
  const float barRowHeight = 2.f * (PROGRESS_BAR_GRAB_RADIUS * static_cast<float>(fontScale)) + 2.f;
  const float padding =
    advanced ? F3DStyle::GetDefaultMargin() * static_cast<float>(fontScale) : 0.f;
  const float windowHeight =
    advanced ? (padding + lineHeight + padding + PROGRESS_BAR_THICKNESS) : barRowHeight;
  return { barRowHeight, windowHeight, padding };
}

constexpr std::string_view SW_CONVERSION_STATUS_PREFIX = "swconversion\x1f";

struct SwConversionStatusView
{
  bool Active = false;
  std::string File;
  std::string Stage;
};

SwConversionStatusView ParseSwConversionStatus(const std::string& info)
{
  if (!info.starts_with(SW_CONVERSION_STATUS_PREFIX))
  {
    return {};
  }
  const std::string_view rest(info.data() + SW_CONVERSION_STATUS_PREFIX.size(),
    info.size() - SW_CONVERSION_STATUS_PREFIX.size());
  const size_t separator = rest.find('\x1f');
  SwConversionStatusView view;
  view.Active = true;
  if (separator == std::string_view::npos)
  {
    view.File = std::string(rest);
  }
  else
  {
    view.File = std::string(rest.substr(0, separator));
    view.Stage = std::string(rest.substr(separator + 1));
  }
  return view;
}

void RenderSwConversionOverlay(const std::string& info, double fontScale)
{
  const SwConversionStatusView status = ParseSwConversionStatus(info);
  if (!status.Active)
  {
    return;
  }
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  const float centerX = viewport->WorkPos.x + viewport->WorkSize.x * 0.5f;
  const float availableWidth = std::max(180.0f, viewport->WorkSize.x - 24.0f);
  ImGui::SetNextWindowPos(
    ImVec2(centerX, viewport->WorkPos.y + 46.0f * static_cast<float>(fontScale)),
    ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.92f);
  ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(availableWidth, 1.0e9f));
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
  if (ImGui::Begin("##SolidWorksConversion", nullptr, flags))
  {
    const float wrapWidth =
      std::max(80.0f, availableWidth - ImGui::GetStyle().WindowPadding.x * 2.0f);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
    ImGui::TextUnformatted(("正在转换：" + status.File).c_str());
    ImGui::TextUnformatted((status.Stage.empty() ? "准备转换…" : status.Stage).c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::SmallButton("取消 (Esc)"))
    {
      vtkOutputWindow::GetInstance()->InvokeEvent(
        vtkF3DUserEvents::TriggerEvent, const_cast<char*>("cancel_sw_conversion"));
    }
    ImGui::SameLine();
    ImGui::TextDisabled("可继续旋转旧模型");
  }
  ImGui::End();
}
}

vtkStandardNewMacro(vtkF3DImguiActor);

//----------------------------------------------------------------------------
vtkF3DImguiActor::vtkF3DImguiActor()
  : Pimpl(new Internals())
{
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::Initialize(vtkOpenGLRenderWindow* renWin)
{
  // release existing context
  this->ReleaseGraphicsResources(renWin);

  ImGuiContext* ctx = ImGui::CreateContext();
  ImGui::SetCurrentContext(ctx);

  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.LogFilename = nullptr;

  // Setup backend name
  io.BackendPlatformName = io.BackendRendererName = "F3D/VTK";
  io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

#if F3D_MODULE_CLIP
  ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
  platformIO.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text)
  { F3DUtils::CopyToClipboard(text); };

  platformIO.Platform_GetClipboardTextFn = [](ImGuiContext*)
  {
    std::string& text =
      *static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
    F3DUtils::GetFromClipboard(text);
    return text.c_str();
  };

  platformIO.Platform_ClipboardUserData = &this->Pimpl->ClipboardText;
#endif

  ImFontConfig fontConfig;

  ImFont* font = nullptr;
  if (this->FontFile.empty())
  {
    // ImGui API is not very helpful with this
    fontConfig.FontDataOwnedByAtlas = false;
    font = io.Fonts->AddFontFromMemoryTTF(
      const_cast<void*>(reinterpret_cast<const void*>(F3DFontBuffer)), sizeof(F3DFontBuffer),
      F3DStyle::FontSizeBase * this->FontScale, &fontConfig);
    ImFont* notiFont = io.Fonts->AddFontFromMemoryTTF(
      const_cast<void*>(reinterpret_cast<const void*>(F3DFontBuffer)), sizeof(F3DFontBuffer),
      F3DStyle::FontSizeBase * this->FontScale * .8f, &fontConfig);
    Pimpl->ExtraFonts["notiFont"] = notiFont;
  }
  else
  {
    font = io.Fonts->AddFontFromFileTTF(
      this->FontFile.c_str(), F3DStyle::FontSizeBase * this->FontScale, &fontConfig);
    ImFont* notiFont = io.Fonts->AddFontFromFileTTF(
      this->FontFile.c_str(), F3DStyle::FontSizeBase * this->FontScale * .8f, &fontConfig);
    Pimpl->ExtraFonts["notiFont"] = notiFont;
  }

  io.Fonts->Build();
  io.FontDefault = font;

  const ImVec4 colTransparent = ImVec4(0.0f, 0.0f, 0.0f, 0.0f); // #000000

  ImGuiStyle* style = &ImGui::GetStyle();
  style->AntiAliasedLines = false;
  style->FrameBorderSize = 0.f;
  style->FramePadding = ImVec2(4, 2);
  style->FrameRounding = 2.f;
  style->GrabRounding = 4.0f;
  style->ScrollbarPadding = 2.f;
  style->WindowBorderSize = 0.f;
  style->WindowPadding = ImVec2(10, 10);
  style->WindowRounding = 8.f;
  style->ScaleAllSizes(this->FontScale);
  style->Colors[ImGuiCol_Text] = ::ColorToImVec4(this->FontColor);
  style->Colors[ImGuiCol_WindowBg] = F3DStyle::imgui::GetBackgroundColor();
  style->Colors[ImGuiCol_FrameBg] = colTransparent;
  style->Colors[ImGuiCol_FrameBgActive] = colTransparent;
  style->Colors[ImGuiCol_ScrollbarBg] = colTransparent;
  style->Colors[ImGuiCol_ScrollbarGrab] = F3DStyle::imgui::GetMidColor();
  style->Colors[ImGuiCol_ScrollbarGrabHovered] = F3DStyle::imgui::GetHighlightColor();
  style->Colors[ImGuiCol_ScrollbarGrabActive] = F3DStyle::imgui::GetHighlightColor();
  style->Colors[ImGuiCol_TextSelectedBg] = F3DStyle::imgui::GetHighlightColor();
  style->Colors[ImGuiCol_CheckMark] = F3DStyle::imgui::GetHighlightColor();
  style->Colors[ImGuiCol_ResizeGrip] = F3DStyle::imgui::GetMidColor();
  style->Colors[ImGuiCol_ResizeGripHovered] = F3DStyle::imgui::GetHighlightColor();
  style->Colors[ImGuiCol_ResizeGripActive] = F3DStyle::imgui::GetHighlightColor();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::ReleaseGraphicsResources(vtkWindow* w)
{
  this->Superclass::ReleaseGraphicsResources(w);
  this->Pimpl->Release(vtkOpenGLRenderWindow::SafeDownCast(w));
}

//----------------------------------------------------------------------------
vtkF3DImguiActor::~vtkF3DImguiActor() = default;

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderSceneHierarchy(vtkOpenGLRenderWindow* renWin)
{
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  assert(viewport);

  constexpr float margin = F3DStyle::GetDefaultMargin();
  const float winHeight = viewport->WorkSize.y - 2.0f * margin;

  float posX = margin;

  if (this->CheatSheetVisible)
  {
    posX += this->Pimpl->CheatSheetWidth + margin;
  }

  std::optional<ImVec2> position;
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
  {
    position = ImVec2(posX, margin);
  }
  const float maxWidth = std::min(
    static_cast<float>(this->SceneHierarchyMaxWidth), viewport->WorkSize.x - posX - margin);
  ::SetupNextWindow(position, std::nullopt);

  // 0.f means auto-fit to content
  ImGui::SetNextWindowSize(ImVec2(0.f, winHeight), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(10.f, winHeight), ImVec2(maxWidth, winHeight));
  ImGuiStyle& style = ImGui::GetStyle();
  style.Colors[ImGuiCol_WindowBg] = ImVec4(
    this->BackdropColor[0], this->BackdropColor[1], this->BackdropColor[2], this->BackdropOpacity);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
    ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove;

  ImGui::Begin("装配树###SceneHierarchy", nullptr, flags);

  ImGui::SetNextItemWidth(-1.f);
  ImGui::InputTextWithHint("##hierarchy_filter", "搜索…", this->SceneHierarchyFilter,
    IM_ARRAYSIZE(this->SceneHierarchyFilter));

  vtkF3DRenderer* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  assert(ren != nullptr);

  vtkF3DMetaImporter* importer = ren->GetMetaImporter();
  assert(importer != nullptr);

  int selectedImporter = -1;
  int selectedNode = -1;
  importer->GetSelectedNode(selectedImporter, selectedNode);
  if (selectedImporter != this->Pimpl->LastSelectedImporter ||
    selectedNode != this->Pimpl->LastSelectedNode)
  {
    this->Pimpl->LastSelectedImporter = selectedImporter;
    this->Pimpl->LastSelectedNode = selectedNode;
    // Only pull the tree to a selection that came from outside the tree itself,
    // a row clicked in the tree is already visible.
    this->Pimpl->ScrollToSelection = !this->Pimpl->SelectionFromTree;
  }
  this->Pimpl->SelectionFromTree = false;
  const bool scrollToSelection = this->Pimpl->ScrollToSelection;
  this->Pimpl->ScrollToSelection = false;

  for (int i = 0; i < importer->GetImporterInfoCount(); i++)
  {
    const vtkF3DMetaImporter::ImporterInfo& info = importer->GetImporterInfo(i);

    std::shared_ptr<std::set<int>> matches;
    if (this->SceneHierarchyFilter[0] != '\0')
    {
      matches = std::make_shared<std::set<int>>();
      std::string needle(this->SceneHierarchyFilter);
      std::transform(needle.begin(), needle.end(), needle.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      std::function<bool(int)> dfs = [&](int id) -> bool
      {
        std::string label = vtkF3DMetaImporter::GetNodeLabel(info.DataAssembly, id);
        label += " " + F3DLocalization::ModelLabel(label);
        std::transform(label.begin(), label.end(), label.begin(),
          [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool match = label.find(needle) != std::string::npos;
        bool childMatch = false;
        for (int child : info.DataAssembly->GetChildNodes(id, false))
        {
          childMatch = dfs(child) || childMatch;
        }
        if (match || childMatch)
        {
          matches->insert(id);
        }
        return match || childMatch;
      };
      dfs(info.DataAssembly->GetRootNode());
    }

    vtkNew<::vtkF3DRenderDataAssemblyVisitor> visitor;
    visitor->SetMatches(matches);
    visitor->SetRenderWindow(renWin);
    visitor->SetMetaImporter(importer);
    visitor->SetImporterIndex(i);
    visitor->SetSelectionFromTreeFlag(&this->Pimpl->SelectionFromTree);
    if (scrollToSelection)
    {
      visitor->SetScrollTarget(selectedImporter, selectedNode);
    }

    info.DataAssembly->Visit(vtkDataAssembly::GetRootNode(), visitor);
  }

  ImGui::End();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderMeasurement(vtkOpenGLRenderWindow* renWin)
{
  using namespace F3DMeasurementTools;
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren)
  {
    return;
  }
  auto& state = ren->GetMeasurement();
  if (!state.PanelVisible)
  {
    return;
  }
  auto signature = [&]()
  {
    return std::tuple(state.Active, state.PanelVisible, state.Tool, state.SnapVertices,
      state.SnapCenter, state.SnapFeature, state.ReplacePoint, state.Decimals, state.InputUnit,
      state.OutputUnit, state.History.size(), state.Report());
  };
  const auto before = signature();
  const auto* viewport = ImGui::GetMainViewport();
  auto* draw = ImGui::GetBackgroundDrawList();
  auto project = [&](const Vec& p, ImVec2& screen)
  {
    ren->SetWorldPoint(p[0], p[1], p[2], 1);
    ren->WorldToDisplay();
    const double* d = ren->GetDisplayPoint();
    screen = ImVec2(viewport->Pos.x + d[0], viewport->Pos.y + renWin->GetSize()[1] - d[1]);
    return d[2] >= 0 && d[2] <= 1;
  };
  auto line = [&](const Vec& a, const Vec& b, ImU32 color)
  {
    ImVec2 x, y;
    if (project(a, x) && project(b, y))
    {
      draw->AddLine(x, y, color, 2.f);
    }
  };
  auto label = [&](const Vec& point, const std::string& text, ImU32 color)
  {
    ImVec2 p;
    if (!project(point, p))
    {
      return;
    }
    const auto size = ImGui::CalcTextSize(text.c_str());
    p.x += 9;
    p.y -= size.y + 7;
    draw->AddRectFilled(ImVec2(p.x - 4, p.y - 2), ImVec2(p.x + size.x + 4, p.y + size.y + 2),
      IM_COL32(20, 25, 32, 225), 3);
    draw->AddText(p, color, text.c_str());
  };
  const ImU32 colors[3] = { IM_COL32(255, 172, 64, 255), IM_COL32(70, 210, 255, 255),
    IM_COL32(210, 145, 255, 255) };
  const auto& value = state.Value;
  for (std::size_t i = 0; i < state.Points.size(); ++i)
  {
    Vec p = state.Points[i].Position;
    if (value.Valid && (state.Tool == Mode::Gap || (state.Tool == Mode::Planes && value.HasLength)))
    {
      p = i == 0 ? value.A : value.B;
    }
    ImVec2 screen;
    if (project(p, screen))
    {
      draw->AddCircleFilled(screen, 5, colors[i % 3]);
      draw->AddCircle(screen, 7, IM_COL32(10, 15, 20, 255), 16, 1.5f);
      label(p,
        state.Tool == Mode::Gap ? (i == 0 ? "最近点 A" : "最近点 B") : "P" + std::to_string(i + 1),
        colors[i % 3]);
    }
  }
  if (value.Valid)
  {
    if (state.Tool == Mode::Distance || state.Tool == Mode::Gap ||
      (state.Tool == Mode::Planes && value.HasLength) || state.Tool == Mode::PointToPlane ||
      state.Tool == Mode::HoleCenterDistance)
    {
      line(value.A, value.B, colors[0]);
      std::ostringstream caption;
      caption << std::fixed << std::setprecision(state.Decimals)
              << state.DisplayLength(value.Length) << ' ' << state.LengthUnitName();
      label(Mul(Add(value.A, value.B), 0.5), caption.str(), IM_COL32_WHITE);
    }
    if (state.Tool == Mode::Angle)
    {
      line(state.Points[0].Position, state.Points[1].Position, colors[0]);
      line(state.Points[1].Position, state.Points[2].Position, colors[1]);
      const Vec a = Sub(state.Points[0].Position, state.Points[1].Position);
      const Vec b = Sub(state.Points[2].Position, state.Points[1].Position);
      Vec n = Cross(a, b);
      if (Norm(n) > Norm(a) * Norm(b) * 1e-12)
      {
        n = Mul(n, 1 / Norm(n));
        const Vec u = Mul(a, 1 / Norm(a)), v = Cross(n, u);
        const double radius = std::min(Norm(a), Norm(b)) * 0.25;
        Vec previous = Add(state.Points[1].Position, Mul(u, radius));
        for (int i = 1; i <= 40; ++i)
        {
          const double angle = value.Degrees * std::acos(-1.) / 180 * i / 40;
          const Vec next = Add(state.Points[1].Position,
            Mul(Add(Mul(u, std::cos(angle)), Mul(v, std::sin(angle))), radius));
          line(previous, next, colors[2]);
          previous = next;
        }
      }
    }
    auto drawRing = [&](const Circle& circle, const char* centerLabel, ImU32 ringColor)
    {
      Vec u =
        Cross(circle.Normal, std::abs(circle.Normal[0]) < 0.9 ? Vec{ 1, 0, 0 } : Vec{ 0, 1, 0 });
      u = Mul(u, 1 / Norm(u));
      const Vec v = Cross(circle.Normal, u);
      Vec previous = Add(circle.Center, Mul(u, circle.Radius));
      for (int i = 1; i <= 96; ++i)
      {
        const double angle = 2 * std::acos(-1.) * i / 96;
        const Vec next = Add(
          circle.Center, Mul(Add(Mul(u, std::cos(angle)), Mul(v, std::sin(angle))), circle.Radius));
        line(previous, next, ringColor);
        previous = next;
      }
      line(circle.Center, Add(circle.Center, Mul(u, circle.Radius)), ringColor);
      label(circle.Center, centerLabel, ringColor);
    };
    if (value.Ring.Valid)
    {
      drawRing(value.Ring, state.Tool == Mode::HoleCenterDistance ? "孔1圆心" : "圆心", colors[2]);
    }
    if (value.Ring2.Valid)
    {
      drawRing(value.Ring2, "孔2圆心", colors[1]);
    }
  }

  constexpr float margin = F3DStyle::GetDefaultMargin();
  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + margin),
    ImGuiCond_FirstUseEver, ImVec2(1, 0));
  ImGui::SetNextWindowSizeConstraints(
    ImVec2(390, 100), ImVec2(600, viewport->WorkSize.y - 2 * margin));
  ImGui::SetNextWindowSize(ImVec2(430, 0), ImGuiCond_FirstUseEver);
  bool open = true;
  if (ImGui::Begin("测量工具###Measurement", &open,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
  {
    int tool = static_cast<int>(state.Tool);
    if (ImGui::Combo("测量方式", &tool,
          "两点距离\0三点夹角（P2为顶点）\0三点定圆\0圆边直径（单击）\0平面关系\0最小表面距离\0点到面距离\0两孔中心距\0"))
    {
      ren->SetMeasureMode(static_cast<Mode>(tool));
    }
    bool active = state.Active;
    if (ImGui::Checkbox("在视口中点选", &active))
    {
      ren->SetMeasuring(active);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(state.Tool == Mode::Planes || state.Tool == Mode::Gap ||
      state.Tool == Mode::Rim || state.Tool == Mode::HoleCenterDistance);
    ImGui::Checkbox("吸附网格顶点", &state.SnapVertices);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("鼠标距命中网格单元的顶点不超过 10 像素时吸附");
    }
    ImGui::SameLine();
    ImGui::Checkbox("吸附解析圆心", &state.SnapCenter);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip(
        "靠近可见完整圆边点选时取解析圆心；仅两点距离、三点夹角、三点定圆和点到面第一个取点");
    }
    ImGui::Checkbox("吸附解析边与端点", &state.SnapFeature);
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("仅支持带实体的直线和圆弧，优先端点、中点，再取边上点，圆心吸附优先");
    }
    ImGui::EndDisabled();
    const char* units = "未知／模型单位\0mm\0cm\0m\0in\0";
    int input = static_cast<int>(state.InputUnit), output = static_cast<int>(state.OutputUnit);
    ImGui::SetNextItemWidth(150);
    if (ImGui::Combo("输入单位", &input, units))
    {
      state.InputUnit = static_cast<Unit>(input);
      if (output == 0)
      {
        state.OutputUnit = state.InputUnit;
      }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(85);
    ImGui::BeginDisabled(state.InputUnit == Unit::Unknown);
    if (ImGui::Combo("显示单位", &output, "与输入一致\0mm\0cm\0m\0in\0"))
    {
      state.OutputUnit = static_cast<Unit>(output);
    }
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(150);
    ImGui::SliderInt("小数位数", &state.Decimals, 0, 6);
    ImGui::Separator();
    if (value.Valid)
    {
      if (value.HasLength)
      {
        ImGui::TextColored(ImVec4(1, .72f, .25f, 1), "%s: %.*f %s",
          state.Tool == Mode::HoleCenterDistance ? "中心距" : (value.Ring.Valid ? "直径" : "距离"), state.Decimals, state.DisplayLength(value.Length),
          state.LengthUnitName());
      }
      if (value.HasAngle)
      {
        ImGui::TextColored(ImVec4(1, .72f, .25f, 1), "夹角：%.*f°", state.Decimals, value.Degrees);
      }
      if (state.Tool == Mode::HoleCenterDistance && value.Ring2.Valid)
      {
        ImGui::Text("孔 1 直径：%.*f %s", state.Decimals, state.DisplayLength(2 * value.Ring.Radius),
          state.LengthUnitName());
        ImGui::Text("孔 2 直径：%.*f %s", state.Decimals, state.DisplayLength(2 * value.Ring2.Radius),
          state.LengthUnitName());
      }
      else if (value.Ring.Valid)
      {
        ImGui::Text("半径：%.*f %s", state.Decimals, state.DisplayLength(value.Ring.Radius),
          state.LengthUnitName());
        ImGui::Text("圆心：%.*f，%.*f，%.*f", state.Decimals,
          state.DisplayLength(value.Ring.Center[0]), state.Decimals,
          state.DisplayLength(value.Ring.Center[1]), state.Decimals,
          state.DisplayLength(value.Ring.Center[2]));
        if (state.Tool == Mode::Rim && !value.Ring.Analytic)
        {
          ImGui::Text(
            "拟合残差：%.6g %s", state.DisplayLength(value.Ring.Residual), state.LengthUnitName());
        }
      }
      if (state.Tool == Mode::Distance || state.Tool == Mode::Gap ||
        (state.Tool == Mode::Planes && value.HasLength))
      {
        const Vec d = Sub(value.B, value.A);
        ImGui::Text("dX %.*f   dY %.*f   dZ %.*f", state.Decimals, state.DisplayLength(d[0]),
          state.Decimals, state.DisplayLength(d[1]), state.Decimals, state.DisplayLength(d[2]));
      }
    }
    else if (state.Active)
    {
      ImGui::TextColored(ImVec4(.4f, .85f, 1, 1), "请选取第 %d / %d 点",
        static_cast<int>(state.Points.size()) + 1, RequiredPoints(state.Tool));
    }
    if (!value.Message.empty())
    {
      ImGui::TextWrapped("%s", value.Message.c_str());
    }
    if (value.Valid && (state.Tool == Mode::Gap || (state.Tool == Mode::Planes && value.HasLength)))
    {
      ImGui::Text("结果点 A：%.*f，%.*f，%.*f", state.Decimals, state.DisplayLength(value.A[0]),
        state.Decimals, state.DisplayLength(value.A[1]), state.Decimals,
        state.DisplayLength(value.A[2]));
      ImGui::Text("结果点 B：%.*f，%.*f，%.*f", state.Decimals, state.DisplayLength(value.B[0]),
        state.Decimals, state.DisplayLength(value.B[1]), state.Decimals,
        state.DisplayLength(value.B[2]));
    }
    if (state.Tool == Mode::Angle)
    {
      ImGui::TextDisabled("按 P1、P2、P3 点选，P2 为角的顶点");
    }
    else if (state.Tool == Mode::Rim)
    {
      ImGui::TextWrapped("请单击闭合圆边，优先读取 CAD 圆边，其余使用网格拟合");
    }
    else if (state.Tool == Mode::Planes)
    {
      ImGui::TextWrapped("点选两个表面三角面。平行时测量无限平面间距，否则显示夹角");
    }
    else if (state.Tool == Mode::Gap)
    {
      ImGui::TextWrapped("点选两个对象，测量完整表面的最小距离。优先使用 OCCT 曲面，缺少曲面时使用显示网格。");
    }
    if (state.ReplacePoint >= 0)
    {
      ImGui::TextColored(ImVec4(.4f, .85f, 1, 1), "下次点击将替换 P%d", state.ReplacePoint + 1);
    }
    for (std::size_t i = 0; i < state.Points.size(); ++i)
    {
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Button(("重选 P" + std::to_string(i + 1)).c_str()))
      {
        state.ReplacePoint = static_cast<int>(i);
        ren->SetMeasuring(true);
      }
      ImGui::SameLine();
      ImGui::Text("%s", state.Points[i].Kind.c_str());
      if (!state.Points[i].Object.empty())
      {
        ImGui::TextWrapped("%s", state.Points[i].Object.c_str());
      }
      const Vec& p = state.Points[i].Position;
      ImGui::TextDisabled("%.*f, %.*f, %.*f", state.Decimals, state.DisplayLength(p[0]),
        state.Decimals, state.DisplayLength(p[1]), state.Decimals, state.DisplayLength(p[2]));
      ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Button("新建"))
    {
      ren->NewMeasurement();
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("保存当前结果到历史记录，并开始新的测量");
    }
    ImGui::SameLine();
    if (ImGui::Button("撤销"))
    {
      ren->UndoMeasurement();
    }
    ImGui::SameLine();
    if (ImGui::Button("清空"))
    {
      ren->ClearMeasurement();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!value.Valid);
    if (ImGui::Button("复制结果"))
    {
      ImGui::SetClipboardText(state.Report().c_str());
    }
    ImGui::EndDisabled();
    if (!state.History.empty() && ImGui::CollapsingHeader("历史记录"))
    {
      for (std::size_t i = 0; i < state.History.size(); ++i)
      {
        const auto& saved = state.History[i];
        ImGui::PushID(static_cast<int>(i) + 100);
        if (ImGui::SmallButton("查看"))
        {
          ren->RestoreMeasurement(i);
        }
        ImGui::SameLine();
        ImGui::Text("%s: %.*f %s", ModeName(saved.Tool), state.Decimals,
          saved.Value.HasLength ? state.DisplayLength(saved.Value.Length) : saved.Value.Degrees,
          saved.Value.HasLength ? state.LengthUnitName() : "°");
        ImGui::PopID();
      }
      if (ImGui::SmallButton("清空历史"))
      {
        state.History.clear();
      }
    }
    ImGui::Separator();
    ImGui::TextDisabled("%s／世界坐标", state.GeometrySource());
    ImGui::TextDisabled("D：暂停／继续　Esc：暂停　退格：撤销");
  }
  ImGui::End();
  if (!open)
  {
    state.PanelVisible = false;
    ren->SetMeasuring(false);
  }
  if (before != signature() && renWin->GetInteractor())
  {
    renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::MeasurementChangedEvent, nullptr);
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderClip(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren)
  {
    return;
  }
  auto& state = ren->GetClipState();
  if (!state.PanelVisible)
  {
    return;
  }

  bool changed = false;
  const auto* viewport = ImGui::GetMainViewport();
  constexpr float margin = F3DStyle::GetDefaultMargin();
  const float initialY =
    ren->GetMeasurement().PanelVisible ? (viewport->WorkPos.y + viewport->WorkSize.y - margin) : (viewport->WorkPos.y + margin);
  const float pivotY = ren->GetMeasurement().PanelVisible ? 1.0f : 0.0f;
  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, initialY), ImGuiCond_FirstUseEver,
    ImVec2(1.0f, pivotY));
  ImGui::SetNextWindowSizeConstraints(
    ImVec2(360, 100), ImVec2(540, viewport->WorkSize.y - 2 * margin));
  ImGui::SetNextWindowSize(ImVec2(390, 0), ImGuiCond_FirstUseEver);

  bool open = true;
  if (ImGui::Begin("剖面工具###ClipPlane", &open,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
  {
    bool enabled = state.Enabled;
    if (ImGui::Checkbox("启用剖切", &enabled))
    {
      ren->SetClipEnabled(enabled);
      changed = true;
    }
    ImGui::SameLine();
    bool planeVisible = state.PlaneVisible;
    if (ImGui::Checkbox("显示剖面平面", &planeVisible))
    {
      ren->SetClipPlaneVisible(planeVisible);
      changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("内壁着色", &state.BackfaceColorEnabled))
    {
      ren->UpdateClipping();
      changed = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("为剖切露出的实体内壁赋予深色，便于区分截面内外");
    }
    if (ImGui::Checkbox("截面封口", &state.CapEnabled))
    {
      ren->UpdateClipping();
      changed = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("用橙色填充封闭的剖切截面，开放轮廓跳过");
    }

    if (ImGui::Checkbox("点击模型定位剖面", &state.PickToPlace))
    {
      changed = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("左键单击模型表面时，将剖面移动到点击位置的切面");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!state.PickToPlace);
    if (ImGui::Checkbox("对齐面法向", &state.AlignToFaceNormal))
    {
      changed = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("开启后，单击斜面将使剖面法向自动贴合该表面");
    }
    ImGui::EndDisabled();

    if (ImGui::Checkbox("拖拽视口平移剖面", &state.DragInViewport))
    {
      changed = true;
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("开启后，在视口按住左键上下拖动将沿法向平移剖面；关闭则恢复旋转视角");
    }

    ImGui::Separator();
    ImGui::TextUnformatted("快捷方向");
    const struct
    {
      const char* Label;
      int Axis;
      bool Flipped;
    } presets[6] = {
      { "+X", 0, false }, { "-X", 0, true },
      { "+Y", 1, false }, { "-Y", 1, true },
      { "+Z", 2, false }, { "-Z", 2, true },
    };
    for (int i = 0; i < 6; ++i)
    {
      if (i > 0)
      {
        ImGui::SameLine();
      }
      if (ImGui::SmallButton(presets[i].Label))
      {
        ren->SetClipAxisPreset(presets[i].Axis, presets[i].Flipped);
        changed = true;
      }
    }

    if (ImGui::Button("反向剖切"))
    {
      ren->FlipClipPlane();
      changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("重置居中"))
    {
      ren->ResetClipPlane();
      changed = true;
    }

    double normal[3];
    ren->GetClipEffectiveNormal(normal);
    ImGui::SameLine();
    ImGui::TextDisabled("法向 (%.2f, %.2f, %.2f)", normal[0], normal[1], normal[2]);

    ImGui::Separator();

    const double dx = state.BoundsValid ? (state.Bounds[1] - state.Bounds[0]) : 2.0;
    const double dy = state.BoundsValid ? (state.Bounds[3] - state.Bounds[2]) : 2.0;
    const double dz = state.BoundsValid ? (state.Bounds[5] - state.Bounds[4]) : 2.0;
    const float halfDiag =
      static_cast<float>(std::max(1e-3, 0.55 * std::sqrt(dx * dx + dy * dy + dz * dz)));

    float normalOffset = static_cast<float>(ren->GetClipNormalOffset());
    ImGui::SetNextItemWidth(-90.0f);
    if (ImGui::SliderFloat("法向偏移", &normalOffset, -halfDiag, halfDiag, "%.3f"))
    {
      ren->SetClipNormalOffset(normalOffset);
      changed = true;
    }

    const char* axisLabels[3] = { "X 位置", "Y 位置", "Z 位置" };
    for (int i = 0; i < 3; ++i)
    {
      const double lo = state.BoundsValid ? state.Bounds[2 * i] : -1.0;
      const double hi = state.BoundsValid ? state.Bounds[2 * i + 1] : 1.0;
      const double pad = std::max(1e-3, 0.1 * (hi - lo));
      float val = static_cast<float>(state.Origin[i]);
      ImGui::SetNextItemWidth(-90.0f);
      if (ImGui::SliderFloat(axisLabels[i], &val, static_cast<float>(lo - pad),
            static_cast<float>(hi + pad), "%.3f"))
      {
        state.Origin[i] = val;
        state.OriginInitialized = true;
        ren->UpdateClipping();
        changed = true;
      }
    }

    ImGui::Separator();
    float yaw = static_cast<float>(state.Yaw);
    float pitch = static_cast<float>(state.Pitch);
    float roll = static_cast<float>(state.Roll);
    ImGui::SetNextItemWidth(-90.0f);
    if (ImGui::SliderFloat("偏航 Yaw", &yaw, -180.0f, 180.0f, "%.1f°"))
    {
      ren->SetClipAngles(yaw, state.Pitch, state.Roll);
      changed = true;
    }
    ImGui::SetNextItemWidth(-90.0f);
    if (ImGui::SliderFloat("俯仰 Pitch", &pitch, -180.0f, 180.0f, "%.1f°"))
    {
      ren->SetClipAngles(state.Yaw, pitch, state.Roll);
      changed = true;
    }
    ImGui::SetNextItemWidth(-90.0f);
    if (ImGui::SliderFloat("滚转 Roll", &roll, -180.0f, 180.0f, "%.1f°"))
    {
      ren->SetClipAngles(state.Yaw, state.Pitch, roll);
      changed = true;
    }

    ImGui::Separator();
    if (ImGui::Checkbox("启用第二剖面（1/4 剖切）", &state.Plane2Enabled))
    {
      ren->UpdateClipping();
      changed = true;
    }
    if (state.Plane2Enabled)
    {
      const char* p2Labels[3] = { "X##p2", "Y##p2", "Z##p2" };
      for (int ax = 0; ax < 3; ++ax)
      {
        if (ax > 0)
        {
          ImGui::SameLine();
        }
        const bool activeAx = (state.Plane2Axis == ax);
        if (activeAx)
        {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.48f, 0.14f, 0.95f));
        }
        if (ImGui::SmallButton(p2Labels[ax]))
        {
          state.Plane2Axis = ax;
          ren->UpdateClipping();
          changed = true;
        }
        if (activeAx)
        {
          ImGui::PopStyleColor();
        }
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("反向##p2"))
      {
        state.Plane2Flipped = !state.Plane2Flipped;
        ren->UpdateClipping();
        changed = true;
      }
      float p2Off = static_cast<float>(state.Plane2Offset);
      ImGui::SetNextItemWidth(-90.0f);
      if (ImGui::SliderFloat("第二面偏移", &p2Off, -halfDiag, halfDiag, "%.3f"))
      {
        state.Plane2Offset = p2Off;
        ren->UpdateClipping();
        changed = true;
      }
    }

    ImGui::Separator();
    ImGui::TextUnformatted("截面轮廓测量");
    auto& sectionState = this->Pimpl->SectionMeasurement;
    if (!state.Plane2Enabled && sectionState.Plane != 1)
    {
      sectionState = {};
      sectionState.Plane = 1;
    }
    if (state.Plane2Enabled)
    {
      if (ImGui::RadioButton("剖面 1##section_plane1", sectionState.Plane == 1))
      {
        if (sectionState.Plane != 1)
        {
          sectionState = {};
          sectionState.Plane = 1;
        }
      }
      ImGui::SameLine();
      if (ImGui::RadioButton("剖面 2##section_plane2", sectionState.Plane == 2))
      {
        if (sectionState.Plane != 2)
        {
          sectionState = {};
          sectionState.Plane = 2;
        }
      }
    }
    if (sectionState.Attempted)
    {
      const auto currentSignature = ren->GetSectionMeasurementSignature(sectionState.Plane);
      if (!(currentSignature == sectionState.Signature))
      {
        const int keepPlane = sectionState.Plane;
        sectionState = {};
        sectionState.Plane = keepPlane;
      }
    }
    if (ImGui::Button("测量截面"))
    {
      sectionState.Result = {};
      sectionState.Error.clear();
      sectionState.HasResult = false;
      sectionState.Attempted = true;
      if (ren->MeasureSectionProfile(sectionState.Plane, sectionState.Result, sectionState.Error))
      {
        sectionState.HasResult = true;
      }
      sectionState.Signature = ren->GetSectionMeasurementSignature(sectionState.Plane);
    }
    if (ImGui::IsItemHovered())
    {
      ImGui::SetTooltip("按当前剖面计算可见显示网格的闭合截面轮廓，仅点击时计算");
    }
    ImGui::TextWrapped("来源：可见显示网格；重叠按实例相加；双平面不互裁");
    if (!sectionState.Error.empty())
    {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
      ImGui::TextWrapped("%s", sectionState.Error.c_str());
      ImGui::PopStyleColor();
    }
    if (sectionState.HasResult && sectionState.Result.Valid)
    {
      const auto& result = sectionState.Result;
      if (result.Complete)
      {
        ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.0f), "完整截面（剖面 %d）", result.Plane);
      }
      else
      {
        ImGui::TextColored(
          ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "部分结果（不完整，剖面 %d）", result.Plane);
      }
      ImGui::Text("实例数：%d（可见 %d）　闭环：%d", result.InstanceCount,
        result.VisibleInstanceCount, result.ClosedLoopCount);
      ImGui::Text("净面积：%.6f mm²", result.AreaMm2);
      ImGui::Text("总周长（含内孔）：%.6f mm", result.PerimeterMm);
      if (result.Plane2Enabled)
      {
        ImGui::TextDisabled("双平面：分别测量所选剖面的完整截面，不受另一剖面裁剪");
      }
      for (const auto& warning : result.Warnings)
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.62f, 0.28f, 1.0f));
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
      }
      if (ImGui::CollapsingHeader("逐环结果"))
      {
        ImGui::BeginChild(
          "##SectionLoops", ImVec2(0.0f, 180.0f), false, ImGuiWindowFlags_NoSavedSettings);
        for (std::size_t i = 0; i < result.Loops.size(); ++i)
        {
          const auto& loop = result.Loops[i];
          ImGui::Text("%zu. 实例 %d  %s  ·  嵌套 %d  ·  %d 点", i + 1, loop.InstanceIndex + 1,
            loop.Hole ? "内孔" : "外环", loop.NestingDepth, loop.PointCount);
          ImGui::Text("    面积 %.4f mm²    周长 %.4f mm", loop.AreaMm2, loop.PerimeterMm);
        }
        ImGui::EndChild();
      }
    }

    ImGui::Separator();
    ImGui::TextDisabled("C：开关剖面　[ / ]：沿法向微调　Ctrl+单击滑条可输入数值");
  }
  ImGui::End();

  if (!open)
  {
    state.PanelVisible = false;
    changed = true;
  }
  if (changed && renWin->GetInteractor())
  {
    renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderToolbar(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren || !renWin->GetInteractor())
  {
    return;
  }
  const auto* viewport = ImGui::GetMainViewport();
  ::RenderSwConversionOverlay(this->FileName, this->FontScale);
  const float viewportWidth = viewport->WorkSize.x;
  if (viewportWidth < 260.0f)
  {
    return;
  }
  const bool singleRowToolbar = viewportWidth >= 700.0f;
  const bool compactToolbar = viewportWidth < 400.0f;

  auto triggerCmd = [](const char* cmd)
  {
    vtkOutputWindow::GetInstance()->InvokeEvent(
      vtkF3DUserEvents::TriggerEvent, const_cast<char*>(cmd));
  };

  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 8.0f),
    ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.78f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 5.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f, 4.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing;

  if (ImGui::Begin("##TopToolbar", nullptr, flags))
  {
    auto toggleBtn = [](const char* label, bool active)
    {
      if (active)
      {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.80f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.56f, 0.88f, 1.0f));
      }
      const bool clicked = ImGui::SmallButton(label);
      if (active)
      {
        ImGui::PopStyleColor(2);
      }
      return clicked;
    };

    if (std::any_of(this->DropBinds.begin(), this->DropBinds.end(),
          [](const auto& bind) { return bind.second == "Ctrl+O"; }))
    {
      if (ImGui::SmallButton("打开"))
      {
        triggerCmd("open_file_dialog");
      }
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("打开模型 (Ctrl+O) · SLDPRT / SLDASM / STEP");
      }
      ImGui::SameLine();
    }
#if defined(__linux__)
    std::string swMode;
    if (!this->FileName.starts_with(SW_CONVERSION_STATUS_PREFIX))
    {
      if (this->FileName.ends_with(" [SW:brep]"))
      {
        swMode = "brep";
      }
      else if (this->FileName.ends_with(" [SW:auto]"))
      {
        swMode = "auto";
      }
      else if (this->FileName.ends_with(" [SW:mesh]"))
      {
        swMode = "mesh";
      }
    }
    if (!swMode.empty())
    {
      const char* swModeLabel =
        swMode == "brep" ? "SW 实体" : (swMode == "auto" ? "SW 自动" : "SW 网格");
      if (ImGui::SmallButton(swModeLabel))
      {
        ImGui::OpenPopup("##SwConversionMode");
      }
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("SolidWorks 转换模式");
      }
      const float swPopupMaxWidth = std::max(160.0f, viewport->WorkSize.x - 24.0f);
      ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(swPopupMaxWidth, 1.0e9f));
      if (ImGui::BeginPopup("##SwConversionMode"))
      {
        if (ImGui::MenuItem("自动 · 优先显示网格", nullptr, swMode == "auto"))
        {
          if (swMode != "auto")
          {
            triggerCmd("sw_mode auto");
          }
        }
        if (ImGui::MenuItem("实体 · 优先解析曲面", nullptr, swMode == "brep"))
        {
          if (swMode != "brep")
          {
            triggerCmd("sw_mode brep");
          }
        }
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + swPopupMaxWidth - 24.0f);
        ImGui::TextDisabled("实体转换更慢，部分零件会回退网格；Esc 可取消");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
      }
      ImGui::SameLine();
    }
#endif
    if (toggleBtn("装配树", this->SceneHierarchyVisible))
    {
      triggerCmd("toggle ui.scene_hierarchy.enable");
    }
    ImGui::SameLine();
    if (toggleBtn("剖面", ren->GetClipEnabled()))
    {
      ren->ToggleClipping();
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
    }
    ImGui::SameLine();
    if (toggleBtn("测量", ren->GetMeasurement().PanelVisible))
    {
      triggerCmd("measure");
    }
    ImGui::SameLine();
    if (!compactToolbar)
    {
      if (toggleBtn("属性", ren->GetPropertiesPanelVisible()))
      {
        ren->SetPropertiesPanelVisible(!ren->GetPropertiesPanelVisible());
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
      }
      ImGui::SameLine();
    }
    if (toggleBtn("清单", ren->GetBOMPanelVisible()))
    {
      triggerCmd("bom_panel toggle");
    }
    ImGui::SameLine();
    auto& explode = ren->GetExplodeState();
    if (toggleBtn("爆炸", explode.PanelVisible || explode.Factor > 0.0))
    {
      explode.PanelVisible = !explode.PanelVisible;
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
    }

    if (singleRowToolbar)
    {
      ImGui::SameLine();
      ImGui::TextDisabled("|");
      ImGui::SameLine();
    }
    if (toggleBtn("分件着色", ren->GetAutoColorByPart()))
    {
      ren->SetAutoColorByPart(!ren->GetAutoColorByPart());
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("边线"))
    {
      triggerCmd("toggle render.show_edges");
    }
    if (!compactToolbar)
    {
      ImGui::SameLine();
      if (ImGui::SmallButton("全部显示"))
      {
        if (vtkF3DMetaImporter* importer = ren->GetMetaImporter())
        {
          importer->ShowAllNodes();
          renWin->GetInteractor()->InvokeEvent(
            vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
        }
      }
    }

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    if (ImGui::SmallButton("前"))
    {
      triggerCmd("set_camera front");
    }
    ImGui::SameLine();
    if (!compactToolbar)
    {
      if (ImGui::SmallButton("右"))
      {
        triggerCmd("set_camera right");
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("俯"))
      {
        triggerCmd("set_camera top");
      }
      ImGui::SameLine();
    }
    if (ImGui::SmallButton("等轴"))
    {
      triggerCmd("set_camera isometric");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("复位"))
    {
      triggerCmd("reset_camera");
    }
    if (!compactToolbar)
    {
      ImGui::SameLine();
      if (ImGui::SmallButton("正交"))
      {
        triggerCmd("toggle scene.camera.orthographic");
      }
    }
  }
  ImGui::End();
  ImGui::PopStyleVar(3);
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderContextMenu(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren || !renWin->GetInteractor())
  {
    return;
  }
  vtkF3DMetaImporter* importer = ren->GetMetaImporter();
  if (!importer)
  {
    return;
  }

  if (ren->ConsumeContextMenuRequest())
  {
    ImGui::OpenPopup("PartContextMenu");
  }

  if (ImGui::BeginPopup("PartContextMenu"))
  {
    const auto& selected = importer->GetSelectedNodes();
    if (!selected.empty())
    {
      if (selected.size() == 1)
      {
        const auto [impIdx, nodeId] = selected[0];
        if (impIdx >= 0 && impIdx < importer->GetImporterInfoCount())
        {
          const auto& info = importer->GetImporterInfo(impIdx);
          const std::string label =
            F3DLocalization::ModelLabel(vtkF3DMetaImporter::GetNodeLabel(info.DataAssembly, nodeId));
          ImGui::TextDisabled("%s", label.c_str());
        }
      }
      else
      {
        ImGui::TextDisabled("已选 %zu 个零件", selected.size());
      }
      ImGui::Separator();

      if (ImGui::MenuItem("隐藏"))
      {
        importer->HideSelectedNodes();
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
      }

      const char* isolateLabel = importer->IsIsolated() ? "恢复隔离前显示" : "孤立显示";
      if (ImGui::MenuItem(isolateLabel))
      {
        importer->ToggleIsolateSelection();
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
      }

      if (ImGui::MenuItem("特写聚焦"))
      {
        ren->UpdateSelection(true);
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
      }

      if (ImGui::MenuItem("查看零件属性"))
      {
        ren->SetPropertiesPanelVisible(true);
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
      }

      double curColor[3] = { 0.8, 0.8, 0.8 };
      double curOpacity = 1.0;
      double curMetallic = 0.0;
      double curRoughness = 0.5;
      const bool hasMat = ren->GetSelectedMaterial(curColor, curOpacity, curMetallic, curRoughness);
      if (hasMat)
      {
        const char* transLabel = curOpacity < 0.9 ? "恢复不透明" : "设为半透明 (30%)";
        if (ImGui::MenuItem(transLabel))
        {
          ren->SetSelectedOpacity(curOpacity < 0.9 ? 1.0 : 0.3);
          renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
        }

        if (ImGui::BeginMenu("修改颜色与材质"))
        {
          float col[3] = { static_cast<float>(curColor[0]), static_cast<float>(curColor[1]),
            static_cast<float>(curColor[2]) };
          float op = static_cast<float>(curOpacity);
          float met = static_cast<float>(curMetallic);
          float rough = static_cast<float>(curRoughness);
          bool matChanged = false;

          matChanged |= ImGui::ColorEdit3("颜色", col);
          matChanged |= ImGui::SliderFloat("不透明度", &op, 0.05f, 1.0f, "%.2f");
          matChanged |= ImGui::SliderFloat("金属度", &met, 0.0f, 1.0f, "%.2f");
          matChanged |= ImGui::SliderFloat("粗糙度", &rough, 0.04f, 1.0f, "%.2f");

          if (matChanged)
          {
            const double newCol[3] = { col[0], col[1], col[2] };
            ren->SetSelectedMaterial(newCol, op, met, rough);
            renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
          }

          ImGui::Separator();
          if (ImGui::Button("恢复原始材质"))
          {
            ren->ResetSelectedMaterial();
            renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
          }
          ImGui::EndMenu();
        }
      }

      if (ImGui::MenuItem("取消选择"))
      {
        importer->ClearSelection();
        ren->UpdateSelection(false);
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
      }

      ImGui::Separator();
    }

    if (importer->CanUndoVisibility())
    {
      if (ImGui::MenuItem("撤销上一步显隐 (Ctrl+Z)"))
      {
        importer->UndoVisibility();
        renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
      }
    }
    if (ImGui::MenuItem("显示全部零件"))
    {
      importer->ShowAllNodes();
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::SceneHierarchyChangedEvent, nullptr);
    }
    if (ImGui::MenuItem("恢复初始视角"))
    {
      vtkOutputWindow::GetInstance()->InvokeEvent(
        vtkF3DUserEvents::TriggerEvent, const_cast<char*>("reset_camera"));
    }

    ImGui::EndPopup();
  }
}

//----------------------------------------------------------------------------
namespace
{
std::string FormatMassNumber(double value)
{
  std::ostringstream out;
  out << std::setprecision(9) << value;
  return out.str();
}

bool ParseMassDensityText(const char* text, std::optional<double>& density, std::string& error)
{
  const std::string raw = text ? text : "";
  const std::size_t first = raw.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
  {
    density.reset();
    error.clear();
    return true;
  }
  const std::size_t last = raw.find_last_not_of(" \t\r\n");
  const std::string trimmed = raw.substr(first, last - first + 1);
  double value = 0.0;
  const auto result = std::from_chars(
    trimmed.data(), trimmed.data() + trimmed.size(), value, std::chars_format::general);
  if (result.ec != std::errc() || result.ptr != trimmed.data() + trimmed.size() ||
    !std::isfinite(value) || value <= 0.0)
  {
    error = "密度必须为有限正数（kg/m³）；留空表示无密度";
    return false;
  }
  density = value;
  error.clear();
  return true;
}
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderPartProperties(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren)
  {
    return;
  }

  auto clearMassResult = [this]()
  {
    this->MassHasResult = false;
    this->MassResult = {};
    this->MassError.clear();
    this->MassStateInitialized = false;
  };
  auto clearMassResultAndDensity = [this, &clearMassResult]()
  {
    clearMassResult();
    this->MassDensity[0] = '\0';
  };
  auto clearInterferenceResult = [this]()
  {
    this->InterferenceHasResult = false;
    this->InterferenceResult = {};
    this->InterferenceError.clear();
    this->InterferenceStateInitialized = false;
  };

  // Selection/model revision tracking runs even while the panel is hidden, so
  // closing and reopening it never revives a stale result or hand-typed density.
  const auto selectionState = ren->GetMassPropertiesSelectionState();
  if (!this->MassSelectionStateInitialized || selectionState != this->MassSelectionState)
  {
    this->MassSelectionState = selectionState;
    this->MassSelectionStateInitialized = true;
    clearMassResultAndDensity();
  }
  else if ((this->MassHasResult || !this->MassError.empty()) && this->MassStateInitialized)
  {
    const auto state = ren->GetMassPropertiesStateSignature();
    if (state != this->MassState)
    {
      clearMassResult();
    }
  }
  if (!this->InterferenceSelectionStateInitialized ||
    selectionState != this->InterferenceSelectionState)
  {
    this->InterferenceSelectionState = selectionState;
    this->InterferenceSelectionStateInitialized = true;
    clearInterferenceResult();
  }
  else if ((this->InterferenceHasResult || !this->InterferenceError.empty()) &&
    this->InterferenceStateInitialized)
  {
    const auto state = ren->GetMassPropertiesStateSignature();
    if (state != this->InterferenceState)
    {
      clearInterferenceResult();
    }
  }

  if (!ren->GetPropertiesPanelVisible())
  {
    return;
  }

  const auto* viewport = ImGui::GetMainViewport();
  constexpr float margin = F3DStyle::GetDefaultMargin();
  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + margin, viewport->WorkPos.y + viewport->WorkSize.y - margin),
    ImGuiCond_FirstUseEver, ImVec2(0.0f, 1.0f));
  const float maxPanelWidth =
    std::min(520.0f, std::max(120.0f, viewport->WorkSize.x - 2.0f * margin));
  const float maxPanelHeight = std::max(80.0f, viewport->WorkSize.y - 2.0f * margin);
  ImGui::SetNextWindowSizeConstraints(
    ImVec2(std::min(320.0f, maxPanelWidth), 80.0f), ImVec2(maxPanelWidth, maxPanelHeight));
  ImGui::SetNextWindowSize(ImVec2(std::min(380.0f, maxPanelWidth), 0), ImGuiCond_FirstUseEver);

  bool open = true;
  if (ImGui::Begin("零件属性###PartProperties", &open,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
  {
    const float scrollHeight = std::min(460.0f, std::max(24.0f, maxPanelHeight - 70.0f));
    ImGui::BeginChild("##PartPropertiesScroll", ImVec2(0.0f, scrollHeight), false,
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_HorizontalScrollbar);
    vtkF3DRenderer::PartPropertiesInfo info;
    int selectedNodeCount = 0;
    if (!ren->GetSelectedPartProperties(info))
    {
      ImGui::TextDisabled("请在视口或装配树中选择一个或多个零件");
    }
    else
    {
      selectedNodeCount = info.SelectedNodeCount;
      ImGui::TextWrapped("%s", info.Title.c_str());
      if (!info.AssemblyPath.empty())
      {
        ImGui::TextDisabled("路径：%s", info.AssemblyPath.c_str());
      }
      ImGui::Separator();
      if (info.BoundsValid)
      {
        ImGui::Text("包围盒尺寸：%.2f × %.2f × %.2f", info.Size[0], info.Size[1], info.Size[2]);
        ImGui::Text("对角线长度：%.2f", info.Diagonal);
        ImGui::Text("中心坐标：(%.2f, %.2f, %.2f)", info.Center[0], info.Center[1], info.Center[2]);
      }
      ImGui::Text("网格规模：%lld 三角面 / %lld 顶点（%d 对象）", info.TriangleCount,
        info.VertexCount, info.ActorCount);
      if (!info.SourceMaterialName.empty() || !info.SourceDensity.empty())
      {
        ImGui::Separator();
        if (!info.SourceMaterialName.empty())
        {
          ImGui::TextWrapped("原始材料：%s", info.SourceMaterialName.c_str());
        }
        if (!info.SourceDensity.empty())
        {
          ImGui::Text("材料密度：%s", info.SourceDensity.c_str());
        }
      }
      if (info.HasMaterial)
      {
        ImGui::Separator();
        ImVec4 swatch(static_cast<float>(info.Color[0]), static_cast<float>(info.Color[1]),
          static_cast<float>(info.Color[2]), static_cast<float>(info.Opacity));
        ImGui::ColorButton("##prop_swatch", swatch, ImGuiColorEditFlags_NoTooltip, ImVec2(18, 18));
        ImGui::SameLine();
        ImGui::Text("不透明度 %.2f  金属度 %.2f  粗糙度 %.2f", info.Opacity, info.Metallic,
          info.Roughness);
      }
      ImGui::Separator();
      if (ImGui::SmallButton("复制属性"))
      {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "零件：" << info.Title << '\n';
        if (!info.AssemblyPath.empty())
        {
          ss << "路径：" << info.AssemblyPath << '\n';
        }
        if (info.BoundsValid)
        {
          ss << "包围盒尺寸：" << info.Size[0] << " x " << info.Size[1] << " x " << info.Size[2]
             << '\n';
          ss << "对角线：" << info.Diagonal << '\n';
          ss << "中心：(" << info.Center[0] << ", " << info.Center[1] << ", " << info.Center[2]
             << ")\n";
        }
        ss << "网格：" << info.TriangleCount << " 三角面 / " << info.VertexCount << " 顶点\n";
        if (!info.SourceMaterialName.empty())
        {
          ss << "原始材料：" << info.SourceMaterialName << '\n';
        }
        if (!info.SourceDensity.empty())
        {
          ss << "材料密度：" << info.SourceDensity << '\n';
        }
        ImGui::SetClipboardText(ss.str().c_str());
      }
    }

    if (selectedNodeCount == 1)
    {
      ImGui::Separator();
      ImGui::TextUnformatted("体积 / 质量计算");
      ImGui::TextDisabled("优先 OCCT 闭合实体 · 回退显示网格 · 均匀密度（kg/m³，可留空）");
      ImGui::SetNextItemWidth(-1.0f);
      if (ImGui::InputTextWithHint("##mass_density", "密度 kg/m³（可选，留空表示无密度）",
            this->MassDensity, IM_ARRAYSIZE(this->MassDensity)))
      {
        clearMassResult();
      }
      if (ImGui::IsItemHovered())
      {
        ImGui::SetTooltip("手动输入均匀密度（kg/m³）；留空表示无密度。不会从材料或旧数据推断，"
                          "切换选择后清空。几何优先取 OCCT 闭合实体，无法获取时回退显示网格。");
      }
      if (ImGui::Button("计算体积 / 质量"))
      {
        std::optional<double> density;
        std::string parseError;
        if (!ParseMassDensityText(this->MassDensity, density, parseError))
        {
          this->MassHasResult = false;
          this->MassResult = {};
          this->MassError = parseError;
        }
        else
        {
          F3DMassProperties::Result result;
          std::string error;
          if (ren->EstimateMassProperties(density, result, error))
          {
            this->MassResult = result;
            this->MassHasResult = true;
            this->MassError.clear();
          }
          else
          {
            this->MassResult = {};
            this->MassHasResult = false;
            this->MassError = error.empty() ? "无法估算体积与质量" : error;
          }
        }
        this->MassSelectionState = ren->GetMassPropertiesSelectionState();
        this->MassSelectionStateInitialized = true;
        this->MassState = ren->GetMassPropertiesStateSignature();
        this->MassStateInitialized = true;
      }
      if (!this->MassError.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", this->MassError.c_str());
        ImGui::PopStyleColor();
      }
      if (this->MassHasResult && this->MassResult.Valid)
      {
        const F3DMassProperties::Result& result = this->MassResult;
        if (result.FromOCCT)
        {
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.95f, 0.55f, 1.0f));
          ImGui::TextUnformatted("几何来源：OCCT 闭合实体");
          ImGui::PopStyleColor();
        }
        else
        {
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
          ImGui::TextUnformatted("几何来源：显示网格估算（未检测自交）");
          ImGui::PopStyleColor();
        }
        ImGui::Text("表面积：%s mm²", FormatMassNumber(result.SurfaceAreaMm2).c_str());
        ImGui::Text("体积：%s mm³", FormatMassNumber(result.VolumeMm3).c_str());
        ImGui::Text("世界质心：(%s, %s, %s) mm", FormatMassNumber(result.CentroidMm[0]).c_str(),
          FormatMassNumber(result.CentroidMm[1]).c_str(),
          FormatMassNumber(result.CentroidMm[2]).c_str());
        if (result.HasDensity)
        {
          ImGui::Text("密度：%s kg/m³", FormatMassNumber(result.DensityKgPerM3).c_str());
          ImGui::Text("质量：%s kg", FormatMassNumber(result.MassKg).c_str());
          ImGui::TextUnformatted("质心惯性矩阵 (kg·mm²)：");
          ImGui::Text("  [ %s  %s  %s ]", FormatMassNumber(result.Ixx).c_str(),
            FormatMassNumber(result.Ixy).c_str(), FormatMassNumber(result.Ixz).c_str());
          ImGui::Text("  [ %s  %s  %s ]", FormatMassNumber(result.Ixy).c_str(),
            FormatMassNumber(result.Iyy).c_str(), FormatMassNumber(result.Iyz).c_str());
          ImGui::Text("  [ %s  %s  %s ]", FormatMassNumber(result.Ixz).c_str(),
            FormatMassNumber(result.Iyz).c_str(), FormatMassNumber(result.Izz).c_str());
        }
        else
        {
          ImGui::TextDisabled("质量与质心惯性矩阵：未计算（未提供密度）");
        }
        if (result.FromOCCT)
        {
          ImGui::TextDisabled("手填均匀密度；基于 OCCT 闭合实体；剖切不截断原始几何。");
        }
        else
        {
          ImGui::TextDisabled("手填均匀密度；基于显示网格估算；未检测自交；剖切不截断原始几何。");
        }
      }
    }

    ImGui::Separator();
    ImGui::TextUnformatted("实体干涉检查");
    if (selectedNodeCount != 2)
    {
      ImGui::TextWrapped("按住 Ctrl 点击两件，检查实体干涉。");
    }
    else
    {
      ImGui::TextWrapped("仅支持两个闭合的 CAD 实体。");
      if (ImGui::Button("检查实体干涉"))
      {
        vtkF3DRenderer::InterferenceResult result;
        std::string error;
        if (ren->ComputeInterference(result, error))
        {
          this->InterferenceResult = result;
          this->InterferenceHasResult = true;
          this->InterferenceError.clear();
        }
        else
        {
          this->InterferenceResult = {};
          this->InterferenceHasResult = false;
          this->InterferenceError = error.empty() ? "无法判断实体干涉" : error;
        }
        this->InterferenceSelectionState = ren->GetMassPropertiesSelectionState();
        this->InterferenceSelectionStateInitialized = true;
        this->InterferenceState = ren->GetMassPropertiesStateSignature();
        this->InterferenceStateInitialized = true;
      }
      if (!this->InterferenceError.empty())
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", this->InterferenceError.c_str());
        ImGui::PopStyleColor();
      }
      if (this->InterferenceHasResult && this->InterferenceResult.Valid)
      {
        ImGui::Text(
          "交集体积：%s mm³", FormatMassNumber(this->InterferenceResult.VolumeMm3).c_str());
        ImGui::TextWrapped("%s", this->InterferenceResult.Message.c_str());
        ImGui::TextWrapped("按内核容差判断，显示网格不参与计算。");
      }
    }
    ImGui::EndChild();
  }
  ImGui::End();

  if (!open)
  {
    ren->SetPropertiesPanelVisible(false);
    if (renWin->GetInteractor())
    {
      renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderExplode(vtkOpenGLRenderWindow* renWin)
{
  auto* ren = vtkF3DRenderer::SafeDownCast(renWin->GetRenderers()->GetFirstRenderer());
  if (!ren)
  {
    return;
  }
  auto& state = ren->GetExplodeState();
  if (!state.PanelVisible)
  {
    return;
  }

  const auto* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
    ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 46.0f),
    ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.0f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 0.0f), ImVec2(520.0f, 300.0f));
  ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_FirstUseEver);

  bool open = true;
  bool changed = false;
  if (ImGui::Begin("爆炸视图###ExplodeView", &open,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
  {
    bool bySub = state.BySubAssembly;
    if (ImGui::Checkbox("按顶层子装配整体爆炸", &bySub))
    {
      ren->SetExplodeFactor(state.Factor, state.Mode, bySub);
      changed = true;
    }

    int mode = state.Mode;
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::Combo("爆炸方式", &mode, "径向爆炸\0仅 X 轴\0仅 Y 轴\0仅 Z 轴\0"))
    {
      ren->SetExplodeFactor(state.Factor, mode, state.BySubAssembly);
      changed = true;
    }

    float factor = static_cast<float>(state.Factor);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::SliderFloat("爆炸系数", &factor, 0.0f, 2.0f, "%.2f"))
    {
      ren->SetExplodeFactor(factor, state.Mode, state.BySubAssembly);
      changed = true;
    }

    if (ImGui::Button("复位归位"))
    {
      ren->ResetExplode();
      changed = true;
    }
  }
  ImGui::End();

  if (!open)
  {
    state.PanelVisible = false;
    changed = true;
  }
  if (changed && renWin->GetInteractor())
  {
    renWin->GetInteractor()->InvokeEvent(vtkF3DUserEvents::ClipChangedEvent, nullptr);
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderDropZone()
{
  if (this->DropZoneVisible)
  {
    ImGuiViewport* viewport = ImGui::GetMainViewport();

    if (viewport->WorkSize.x < 10 || viewport->WorkSize.y < 10)
    {
      return;
    }

    const ImVec4 colorImv = ::ColorToImVec4(this->FontColor);
    const ImU32 color =
      IM_COL32(colorImv.x * 255, colorImv.y * 255, colorImv.z * 255, colorImv.w * 255);

    const int dropzonePad =
      static_cast<int>(std::min(viewport->WorkSize.x, viewport->WorkSize.y) * 0.1);
    const int dropZoneW = viewport->WorkSize.x - dropzonePad * 2;
    const int dropZoneH = viewport->WorkSize.y - dropzonePad * 2;

    constexpr float tickThickness = 3.0f;
    constexpr float tickLength = 10.0f;
    const int halfTickThickness = static_cast<int>(std::ceil(tickThickness / 2.f));

    const int tickNumberW = static_cast<int>(std::ceil(dropZoneW / (tickLength * 2.0f)));
    const int tickNumberH = static_cast<int>(std::ceil(dropZoneH / (tickLength * 2.0f)));

    const double tickSpaceW =
      static_cast<double>(dropZoneW - tickNumberW * tickLength + 1) / (tickNumberW - 1);
    const double tickSpaceH =
      static_cast<double>(dropZoneH - tickNumberH * tickLength + 1) / (tickNumberH - 1);

    ::SetupNextWindow(ImVec2(0, 0), viewport->WorkSize);
    ImGui::SetNextWindowBgAlpha(0.f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
      ImGuiWindowFlags_NoMouseInputs;

    ImGui::Begin("DropZoneText", nullptr, flags);
    /* Use background draw list to prevent "ignoring" NoBringToFrontOnFocus */
    ImDrawList* drawList = ImGui::GetBackgroundDrawList();

    // Logo rendering
    if (this->DropZoneLogoVisible && this->Pimpl->LogoTexture)
    {
      const float logoDisplayWidth = ::LOGO_DISPLAY_WIDTH;
      const float logoDisplayHeight = ::LOGO_DISPLAY_HEIGHT;
      const ImVec2 center = viewport->GetWorkCenter();
      const ImVec2 logoPos(center.x - logoDisplayWidth * ::DROPZONE_MARGIN,
        center.y - logoDisplayHeight * ::DROPZONE_MARGIN);

      // VTK texture pointer to ImTextureID cast (void*)
      const ImTextureID texID = reinterpret_cast<ImTextureID>(this->Pimpl->LogoTexture.Get());

      drawList->AddImage(texID, logoPos,
        ImVec2(logoPos.x + logoDisplayWidth, logoPos.y + logoDisplayHeight), ImVec2(0, 1),
        ImVec2(1, 0));
    }

    const ImVec2 p0(dropzonePad, dropzonePad);
    const ImVec2 p1(dropzonePad + dropZoneW, dropzonePad + dropZoneH);

    // Border lines
    for (float x = p0.x - 1; x < p1.x; x += tickLength + tickSpaceW)
    {
      const float y0 = p0.y + halfTickThickness;
      const float x1 = std::min(p1.x, x + tickLength);
      drawList->AddLine(ImVec2(x, y0), ImVec2(x1, y0), color, tickThickness);
      drawList->AddLine(ImVec2(x, p1.y), ImVec2(x1, p1.y), color, tickThickness);
    }

    // Draw left and right line
    for (float y = p0.y; y < p1.y; y += tickLength + tickSpaceH)
    {
      const float x1 = p1.x - halfTickThickness;
      const float y1 = std::min(p1.y, y + tickLength);
      drawList->AddLine(ImVec2(p0.x, y), ImVec2(p0.x, y1), color, tickThickness);
      drawList->AddLine(ImVec2(x1, y), ImVec2(x1, y1), color, tickThickness);
    }

    ImGui::End();

    // If DropText is provided, render and skip binds
    if (!this->DropText.empty())
    {
      const ImVec2 textSize = ImGui::CalcTextSize(this->DropText.c_str());
      const ImVec2 textPos(viewport->GetWorkCenter().x - textSize.x * ::DROPZONE_MARGIN,
        viewport->GetWorkCenter().y - ::DROPZONE_MARGIN * textSize.y + ::LOGO_DISPLAY_HEIGHT / 2 +
          ::DROPZONE_LOGO_TEXT_PADDING);
      drawList->AddText(textPos, ImColor(::ColorToImVec4(this->FontColor)), this->DropText.c_str());
      return;
    }

    float maxDescTextWidth = 0.0f;
    float maxBindingsTextWidth = 0.0f;
    const float spacingX = ImGui::GetStyle().ItemSpacing.x;
    const float plusWidth = ImGui::CalcTextSize("+").x;

    // Compute widths
    for (const auto& pair : this->DropBinds)
    {
      const auto& desc = pair.first;
      const auto& bind = pair.second;

      const ImVec2 descSize = ImGui::CalcTextSize(desc.c_str());
      maxDescTextWidth = std::max(maxDescTextWidth, descSize.x);

      auto keys = ::SplitBindings(bind, '+');
      float totalBindingsWidth = std::accumulate(keys.begin(), keys.end(),
        0.0f, // use float init since CalcTextSize returns float
        [](float sum, const std::string& key)
        {
          return sum + ImGui::CalcTextSize(key.c_str()).x +
            ::DROPZONE_MARGIN * ::DROPZONE_LOGO_TEXT_PADDING;
        });

      if (keys.size() > 1)
      {
        totalBindingsWidth += (keys.size() - 1) * (spacingX + plusWidth + spacingX);
      }

      maxBindingsTextWidth = std::max(maxBindingsTextWidth, totalBindingsWidth);
    }

    const ImColor descTextColor = ::ColorToImVec4(this->FontColor);
    const ImColor bindingRectColor = F3DStyle::imgui::GetMidColor();
    const ImColor bindingTextColor = ::ColorToImVec4(this->FontColor);

    const float tableWidth =
      maxDescTextWidth + maxBindingsTextWidth + ::DROPZONE_LOGO_TEXT_PADDING + spacingX;

    // Position table below logo if needed
    ImVec2 startPos;
    if (this->DropZoneLogoVisible && this->Pimpl->LogoTexture)
    {
      startPos = ImVec2(viewport->GetWorkCenter().x - tableWidth * ::DROPZONE_MARGIN,
        viewport->GetWorkCenter().y + ::LOGO_DISPLAY_HEIGHT / 2 + ::DROPZONE_MARGIN);
    }
    else
    {
      startPos = ImVec2(
        viewport->GetWorkCenter().x - tableWidth * ::DROPZONE_MARGIN, viewport->GetWorkCenter().y);
    }

    ImVec2 cursor = startPos;

    for (const auto& pair : this->DropBinds)
    {
      const auto& desc = pair.first;
      const auto& bind = pair.second;

      drawList->AddText(cursor, descTextColor, desc.c_str());
      const float rowHeight =
        ImGui::GetTextLineHeightWithSpacing() + ::DROPZONE_MARGIN * ::DROPZONE_LOGO_TEXT_PADDING;

      const float xBindings = cursor.x + maxDescTextWidth + ::DROPZONE_LOGO_TEXT_PADDING;
      ImVec2 bindingPos(xBindings, cursor.y);

      auto keys = ::SplitBindings(bind, '+');
      for (size_t k = 0; k < keys.size(); ++k)
      {
        const std::string& key = keys[k];
        const ImVec2 textSize = ImGui::CalcTextSize(key.c_str());
        const ImVec2 padding(::DROPZONE_PADDING_X, ::DROPZONE_PADDING_Y);

        const ImVec2 rectMin = ImVec2(bindingPos.x, bindingPos.y);
        const ImVec2 rectMax =
          ImVec2(rectMin.x + textSize.x + padding.x * 2, rectMin.y + textSize.y + padding.y * 2);

        drawList->AddRectFilled(rectMin, rectMax, bindingRectColor, 4.0f);
        drawList->AddText(
          ImVec2(rectMin.x + padding.x, rectMin.y + padding.y), bindingTextColor, key.c_str());

        bindingPos.x = rectMax.x + spacingX;

        if (k < keys.size() - 1)
        {
          drawList->AddText(bindingPos, descTextColor, "+");
          bindingPos.x += plusWidth + spacingX;
        }
      }
      cursor.y += rowHeight;
    }
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderFileName()
{
  if (::ParseSwConversionStatus(this->FileName).Active)
  {
    return;
  }
  if (!this->FileName.empty())
  {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    constexpr float margin = F3DStyle::GetDefaultMargin();
    ImVec2 winSize = ImGui::CalcTextSize(this->FileName.c_str());
    winSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
    winSize.y += 2.f * ImGui::GetStyle().WindowPadding.y;

    // Adjust position if HDRIFileName is also visible
    float totalWidth = winSize.x;
    if (this->HDRIFileNameVisible && !this->HDRIFileName.empty())
    {
      ImVec2 hdriWinSize = ImGui::CalcTextSize(this->HDRIFileName.c_str());
      hdriWinSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
      totalWidth += hdriWinSize.x + ImGui::GetStyle().WindowPadding.x;
    }

    ::SetupNextWindow(ImVec2(viewport->GetWorkCenter().x - 0.5f * totalWidth, margin), winSize);
    ImGuiStyle& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_WindowBg] = ImVec4(this->BackdropColor[0], this->BackdropColor[1],
      this->BackdropColor[2], this->BackdropOpacity);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

    ImGui::Begin("FileName", nullptr, flags);
    ImGui::TextUnformatted(this->FileName.c_str());
    ImGui::End();
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderMetaData()
{
  const ImGuiViewport* viewport = ImGui::GetMainViewport();

  constexpr float margin = F3DStyle::GetDefaultMargin();

  ImVec2 winSize = ImGui::CalcTextSize(this->MetaData.c_str());
  winSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
  winSize.y += 2.f * ImGui::GetStyle().WindowPadding.y;

  ::SetupNextWindow(ImVec2(viewport->WorkSize.x - winSize.x - margin,
                      viewport->GetWorkCenter().y - 0.5f * winSize.y),
    winSize);
  ImGuiStyle& style = ImGui::GetStyle();
  style.Colors[ImGuiCol_WindowBg] = ImVec4(
    this->BackdropColor[0], this->BackdropColor[1], this->BackdropColor[2], this->BackdropOpacity);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

  ImGui::Begin("MetaData", nullptr, flags);
  ImGui::TextUnformatted(this->MetaData.c_str());
  ImGui::End();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderHDRIFileName()
{
  if (!this->HDRIFileName.empty())
  {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    constexpr float margin = F3DStyle::GetDefaultMargin();
    ImVec2 winSize = ImGui::CalcTextSize(this->HDRIFileName.c_str());
    winSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
    winSize.y += 2.f * ImGui::GetStyle().WindowPadding.y;

    // Adjust position if FileName is also visible
    float totalWidth = winSize.x;
    float winOffsetX = 0.f;
    if (this->FileNameVisible && !this->FileName.empty())
    {
      ImVec2 fileWinSize = ImGui::CalcTextSize(this->FileName.c_str());
      fileWinSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
      totalWidth += fileWinSize.x + ImGui::GetStyle().WindowPadding.x;
      winOffsetX = fileWinSize.x + ImGui::GetStyle().WindowPadding.x;
    }

    ::SetupNextWindow(
      ImVec2(viewport->GetWorkCenter().x - 0.5f * totalWidth + winOffsetX, margin), winSize);
    ImGuiStyle& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_WindowBg] = ImVec4(this->BackdropColor[0], this->BackdropColor[1],
      this->BackdropColor[2], this->BackdropOpacity);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

    ImGui::Begin("HDRIFileName", nullptr, flags);
    ImGui::TextUnformatted(this->HDRIFileName.c_str());
    ImGui::End();
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderCheatSheet()
{
  const ImGuiViewport* viewport = ImGui::GetMainViewport();

  constexpr float margin = F3DStyle::GetDefaultMargin();
  constexpr float padding = 16.f;
  const float plusWidth = ImGui::CalcTextSize("+").x;
  const float spacingX = ImGui::GetStyle().ItemSpacing.x;

  auto caseInsensitiveContains = [](const std::string& haystack, const std::string& needle)
  {
    std::string lowerHaystack = haystack;
    std::string lowerNeedle = needle;
    std::ranges::transform(
      lowerHaystack, lowerHaystack.begin(), [](unsigned char c) { return std::tolower(c); });
    std::ranges::transform(
      lowerNeedle, lowerNeedle.begin(), [](unsigned char c) { return std::tolower(c); });
    return lowerHaystack.find(lowerNeedle) != std::string::npos;
  };

  const std::string filterStr(this->Pimpl->SearchFilter.data());
  const bool hasFilter = !filterStr.empty();
  const auto searchMode = this->Pimpl->CurrentSearchMode;

  auto entryMatches = [&](const std::string& bind, const std::string& desc)
  {
    if (!hasFilter)
    {
      return true;
    }
    if (searchMode == Internals::SearchMode::Description)
    {
      return caseInsensitiveContains(desc, filterStr);
    }
    return caseInsensitiveContains(bind, filterStr);
  };

  float textHeight = 0.f;

  // Use to create all rect with same size
  float maxBindingTextWidth = 0.f;
  float maxDescTextWidth = 0.f;
  float maxValueTextWidth = 0.f;

  const float searchBarHeight =
    ImGui::GetTextLineHeightWithSpacing() * 2.f + ImGui::GetStyle().ItemSpacing.y;
  textHeight += searchBarHeight;

  for (const auto& [group, content] : this->CheatSheet)
  {
    textHeight +=
      ImGui::GetTextLineHeightWithSpacing() + 2 * ImGui::GetStyle().SeparatorTextPadding.y;
    for (const auto& [bind, desc, val, type] : content)
    {
      textHeight += ImGui::GetTextLineHeightWithSpacing();

      auto keys = ::SplitBindings(bind, '+');

      float bindingLineWidth = std::accumulate(keys.begin(), keys.end(),
        0.0f, // use float init since CalcTextSize returns float
        [](float sum, const std::string& key) { return sum + ImGui::CalcTextSize(key.c_str()).x; });

      if (keys.size() > 1)
      {
        bindingLineWidth += (keys.size() - 1) * (spacingX + plusWidth + spacingX);
      }
      maxBindingTextWidth = std::max(maxBindingTextWidth, bindingLineWidth);

      const ImVec2 descriptionLineSize = ImGui::CalcTextSize(desc.c_str());
      maxDescTextWidth = std::max(maxDescTextWidth, descriptionLineSize.x);

      const std::string cyclingValue = "< " + val + " >";
      const ImVec2 valueLineSize = ImGui::CalcTextSize(cyclingValue.c_str());
      maxValueTextWidth = std::max(maxValueTextWidth, valueLineSize.x);

      this->Pimpl->CheatSheetWidth = maxBindingTextWidth + maxDescTextWidth + maxValueTextWidth;
    }
  }

  this->Pimpl->CheatSheetWidth += ImGui::GetStyle().ScrollbarSize + 4.f * padding;
  textHeight += 2.f * ImGui::GetStyle().WindowPadding.y;

  const float winTop = std::max(margin, (viewport->WorkSize.y - textHeight) * 0.5f);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));

  ::SetupNextWindow(ImVec2(margin, winTop),
    ImVec2(
      this->Pimpl->CheatSheetWidth, std::min(viewport->WorkSize.y - (2 * margin), textHeight)));
  ImGuiStyle& style = ImGui::GetStyle();
  style.Colors[ImGuiCol_WindowBg] = ImVec4(
    this->BackdropColor[0], this->BackdropColor[1], this->BackdropColor[2], this->BackdropOpacity);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoBringToFrontOnFocus;

  ImGui::Begin("CheatSheet", nullptr, flags);

  if (this->Pimpl->SearchFocusRequested)
  {
    ImGui::SetKeyboardFocusHere();
    this->Pimpl->SearchFocusRequested = false;
  }
  ImGui::PushStyleColor(ImGuiCol_FrameBg, F3DStyle::imgui::GetMidColor());
  ImGui::PushItemWidth(-1);
  ImGui::InputTextWithHint("##SearchFilter", "搜索…", this->Pimpl->SearchFilter.data(),
    this->Pimpl->SearchFilter.size(), ImGuiInputTextFlags_EscapeClearsAll);
  ImGui::PopItemWidth();
  ImGui::PopStyleColor();

  if (ImGui::RadioButton(
        "功能说明", this->Pimpl->CurrentSearchMode == Internals::SearchMode::Description))
  {
    this->Pimpl->CurrentSearchMode = Internals::SearchMode::Description;
    this->Pimpl->SearchFocusRequested = true;
  }
  ImGui::SameLine();
  if (ImGui::RadioButton(
        "快捷键", this->Pimpl->CurrentSearchMode == Internals::SearchMode::Keybind))
  {
    this->Pimpl->CurrentSearchMode = Internals::SearchMode::Keybind;
    this->Pimpl->SearchFocusRequested = true;
  }

  for (const auto& [group, list] : this->CheatSheet)
  {
    bool groupHasMatch = false;
    for (const auto& [bind, desc, val, type] : list)
    {
      if (entryMatches(bind, desc))
      {
        groupHasMatch = true;
        break;
      }
    }
    if (!groupHasMatch)
    {
      continue;
    }

    ImGui::SeparatorText(F3DLocalization::Chinese(group).c_str());
    ImGui::BeginTable("BindingsTable", 3);
    ImGui::TableSetupColumn("功能说明", ImGuiTableColumnFlags_WidthFixed, maxDescTextWidth);
    ImGui::TableSetupColumn("当前值", ImGuiTableColumnFlags_WidthFixed, maxValueTextWidth);
    ImGui::TableSetupColumn("按键", ImGuiTableColumnFlags_WidthStretch, maxBindingTextWidth);
    for (const auto& [bind, desc, val, type] : list)
    {
      if (!entryMatches(bind, desc))
      {
        continue;
      }

      ImVec4 bindingTextColor, bindingRectColor, descTextColor, valueTextColor;

      if (type == CheatSheetBindingType::TOGGLE && val == "ON")
      {
        bindingTextColor = F3DStyle::imgui::GetBackgroundColor();
        bindingRectColor = F3DStyle::imgui::GetWarningColor();
        descTextColor = F3DStyle::imgui::GetWarningColor();
        valueTextColor = F3DStyle::imgui::GetWarningColor();
      }
      else
      {
        bindingTextColor = ::ColorToImVec4(this->FontColor);
        bindingRectColor = F3DStyle::imgui::GetMidColor();
        descTextColor = ::ColorToImVec4(this->FontColor);
        valueTextColor = F3DStyle::imgui::GetHighlightColor();
      }

      ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetTextLineHeightWithSpacing() + margin);

      ImGui::TableNextColumn();
      ImGui::TextColored(descTextColor, "%s", desc.c_str());

      ImGui::TableNextColumn();
      if (type == CheatSheetBindingType::CYCLIC)
      {
        ImGui::TextColored(valueTextColor, "< %s >", F3DLocalization::Chinese(val).c_str());
      }
      else if (type == CheatSheetBindingType::NUMERICAL || type == CheatSheetBindingType::OTHER)
      {
        ImGui::TextColored(valueTextColor, "%s", F3DLocalization::Chinese(val).c_str());
      }

      ImGui::TableNextColumn();

      ImVec2 topBindingCorner, bottomBindingCorner;
      std::vector<std::string> splittedBinding = ::SplitBindings(bind, '+');
      const float maxCursorPosX = ImGui::GetCursorPosX() + ImGui::GetColumnWidth();
      const float posX = maxCursorPosX - ImGui::CalcTextSize(bind.c_str()).x - ImGui::GetScrollX() -
        ((splittedBinding.size() * 2) - 1) * spacingX;
      ImGui::SetCursorPosX(posX);
      for (const std::string& key : splittedBinding)
      {
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->ChannelsSplit(2);
        drawList->ChannelsSetCurrent(1);
        ImGui::TextColored(bindingTextColor, "%s", key.c_str());
        drawList->ChannelsSetCurrent(0);
        topBindingCorner =
          ImVec2(ImGui::GetItemRectMin().x - margin, ImGui::GetItemRectMin().y - (margin * .5f));
        bottomBindingCorner =
          ImVec2(ImGui::GetItemRectMax().x + margin, ImGui::GetItemRectMax().y + (margin * .5f));
        drawList->AddRectFilled(
          topBindingCorner, bottomBindingCorner, ImColor(bindingRectColor), 5.f);
        drawList->ChannelsMerge();
        if (key != splittedBinding.back())
        {
          ImGui::SameLine();
          ImGui::Text("+");
        }
        ImGui::SameLine();
      }
    }

    ImGui::EndTable();
  }

  ImGui::End();
  ImGui::PopStyleVar();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderFpsCounter()
{
  const ImGuiViewport* viewport = ImGui::GetMainViewport();

  constexpr float margin = F3DStyle::GetDefaultMargin();

  std::string fpsString = std::to_string(this->FpsValue);
  fpsString += " fps";

  ImVec2 winSize = ImGui::CalcTextSize(fpsString.c_str());
  winSize.x += 2.f * ImGui::GetStyle().WindowPadding.x;
  winSize.y += 2.f * ImGui::GetStyle().WindowPadding.y;

  float posX = viewport->WorkSize.x - winSize.x - margin;
  if (this->ConsoleBadgeEnabled)
  {
    vtkF3DImguiConsole* console = vtkF3DImguiConsole::SafeDownCast(vtkOutputWindow::GetInstance());
    if (console && console->IsBadgeVisible())
    {
      const ImVec2 badgeSize = console->GetBadgeSize();
      posX = viewport->WorkSize.x - winSize.x - badgeSize.x - 2.f * margin;
    }
  }
  ImVec2 position(posX, margin);

  ::SetupNextWindow(position, winSize);
  ImGuiStyle& style = ImGui::GetStyle();
  style.Colors[ImGuiCol_WindowBg] = ImVec4(
    this->BackdropColor[0], this->BackdropColor[1], this->BackdropColor[2], this->BackdropOpacity);

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

  ImGui::Begin("FpsCounter", nullptr, flags);
  ImGui::TextUnformatted(fpsString.c_str());
  ImGui::End();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderAnimationProgressBar()
{
  const double rangeMin = this->AnimationTimeRange.first;
  const double rangeMax = this->AnimationTimeRange.second;
  const double span = rangeMax - rangeMin;
  if (span <= 0.0)
  {
    return;
  }

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  constexpr float margin = F3DStyle::GetDefaultMargin();

  // The progress bar itself looks the same in both modes.
  // "advanced" mode additionally draws key frame markers and a text
  // row (start/end/current times and the animation name) above the bar.
  const bool advanced = (this->AnimationProgressMode == AnimationProgressBarMode::ADVANCED);

  const float grabRadius = ::PROGRESS_BAR_GRAB_RADIUS * this->FontScale;
  const float lineHeight = ImGui::GetTextLineHeight();
  const float barWidth = viewport->WorkSize.x;

  const ::ProgressBarLayout layout =
    ::ComputeProgressBarLayout(this->FontScale, advanced, lineHeight);
  const float winY = viewport->WorkSize.y - layout.windowHeight;

  ::SetupNextWindow(ImVec2(0.f, winY), ImVec2(barWidth, layout.windowHeight));
  ImGui::SetNextWindowBgAlpha(0.f);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
  ImGui::Begin("AnimationProgress", nullptr,
    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
      ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoBringToFrontOnFocus);

  // Submitted before other overlays (see vtkF3DUIActor::RenderOverlay) so it stays bottom-most;
  // NoBringToFrontOnFocus keeps it there when its seek button is clicked.

  ImDrawList* drawList = ImGui::GetWindowDrawList();

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float contentTop = origin.y + layout.padding;
  const float barBottom = origin.y + layout.windowHeight;
  const float barTop = barBottom - layout.barRowHeight;
  const ImVec2 barMin(origin.x, barBottom - ::PROGRESS_BAR_THICKNESS);
  const ImVec2 barMax(origin.x + barWidth, barBottom);

  // Map an animation time to its horizontal position on the bar
  const auto timeToX = [&](double time)
  {
    const float frac = std::clamp(static_cast<float>((time - rangeMin) / span), 0.f, 1.f);
    return barMin.x + frac * barWidth;
  };

  const ImColor fillColor = ::ColorToImVec4(this->AnimationProgressColor);
  const ImColor textColor = ImColor(F3DStyle::imgui::GetHighlightColor());
  const ImColor fontColor = ::ColorToImVec4(this->FontColor);

  if (advanced)
  {
    const ImColor backdropColor = ImColor(ImVec4(this->BackdropColor[0], this->BackdropColor[1],
      this->BackdropColor[2], this->BackdropOpacity));
    drawList->AddRectFilled(origin, ImVec2(origin.x + barWidth, barBottom), backdropColor, 0.f);
  }

  // Invisible button over the bar row captures click/drag
  ImGui::SetCursorScreenPos(ImVec2(origin.x, barTop));
  ImGui::InvisibleButton("##animSeek", ImVec2(barWidth, layout.barRowHeight));
  const bool active = ImGui::IsItemActive();
  const bool hovered = ImGui::IsItemHovered();

  const float mouseFrac = std::clamp((ImGui::GetIO().MousePos.x - barMin.x) / barWidth, 0.f, 1.f);
  const double mouseTime = rangeMin + static_cast<double>(mouseFrac) * span;

  if (active)
  {
    // Jump to the exact time under the cursor
    const std::string command = "jump_to_time " + std::to_string(mouseTime);
    vtkOutputWindow::GetInstance()->InvokeEvent(
      vtkF3DUserEvents::TriggerEvent, const_cast<char*>(command.c_str()));
  }

  // Filled portion of progress bar up to the current time
  drawList->AddRectFilled(
    barMin, ImVec2(timeToX(this->AnimationCurrentTime), barMax.y), fillColor, 0.f);

  // Advanced mode only: key frame markers, then time/name labels and the hover tooltip
  if (advanced)
  {
    // Key frame markers
    for (const double kf : this->AnimationKeyFrames)
    {
      const float kfX = timeToX(kf);
      drawList->AddLine(
        ImVec2(kfX, barMin.y - 2.f), ImVec2(kfX, barMax.y), fontColor, 1.f * this->FontScale);
    }

    // Time/name labels above the bar and the hover tooltip
    auto label = [](double t) -> std::string
    {
      std::ostringstream oss;
      oss << std::fixed << std::setprecision(2) << t << "s";
      return oss.str();
    };

    const std::string startLabel = label(rangeMin);
    const std::string endLabel = label(rangeMax);
    const std::string currentLabel = label(this->AnimationCurrentTime);

    drawList->AddText(ImVec2(origin.x + margin, contentTop), textColor, startLabel.c_str());
    const float endWidth = ImGui::CalcTextSize(endLabel.c_str()).x;
    drawList->AddText(
      ImVec2(origin.x + barWidth - margin - endWidth, contentTop), textColor, endLabel.c_str());

    std::string nameLabel = this->AnimationName;
    if (this->AnimationSpeedFactor != 1.0)
    {
      const std::string speedLabel = "(x" + ::FormatSpeedFactor(this->AnimationSpeedFactor) + ")";
      nameLabel += nameLabel.empty() ? speedLabel : " " + speedLabel;
    }

    // Animation name and current time.
    const bool hasName = !nameLabel.empty();
    const float nameWidth = hasName ? ImGui::CalcTextSize(nameLabel.c_str()).x : 0.f;
    const float gapWidth = hasName ? ImGui::CalcTextSize("  ").x : 0.f;
    const float curWidth = ImGui::CalcTextSize(currentLabel.c_str()).x;
    float cursorX = origin.x + (barWidth - (nameWidth + gapWidth + curWidth)) * 0.5f;
    if (hasName)
    {
      drawList->AddText(ImVec2(cursorX, contentTop), fontColor, nameLabel.c_str());
      cursorX += nameWidth + gapWidth;
    }
    drawList->AddText(ImVec2(cursorX, contentTop), textColor, currentLabel.c_str());

    // Hover tooltip showing the time we would jump to. If the cursor is near a
    // key frame marker, show key frame time.
    if (hovered)
    {
      bool onKeyFrame = false;
      double keyFrameTime = 0.0;
      float nearestDist = grabRadius;
      for (const double kf : this->AnimationKeyFrames)
      {
        const float dist = std::fabs(ImGui::GetIO().MousePos.x - timeToX(kf));
        if (dist <= nearestDist)
        {
          nearestDist = dist;
          keyFrameTime = kf;
          onKeyFrame = true;
        }
      }

      const std::string tooltipText =
        onKeyFrame ? "Key frame\n" + label(keyFrameTime) : label(mouseTime);

      // Restore padding for tooltip
      const float tooltipPadding = margin * this->FontScale;
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(tooltipPadding, tooltipPadding));

      // The tooltip tracks the cursor horizontally but stays at a fixed height
      const float tooltipTextWidth = ImGui::CalcTextSize(tooltipText.c_str()).x;
      const float tooltipHalfWidth = 0.5f * (tooltipTextWidth + 2.f * tooltipPadding);
      const float tooltipX = std::clamp(
        ImGui::GetIO().MousePos.x, barMin.x + tooltipHalfWidth, barMax.x - tooltipHalfWidth);
      ImGui::SetNextWindowPos(
        ImVec2(tooltipX, barMin.y - 2.f * this->FontScale), ImGuiCond_Always, ImVec2(0.5f, 1.f));
      ImGui::BeginTooltip();
      // Center each line within the auto-sized tooltip borders.
      std::istringstream tooltipLines(tooltipText);
      std::string tooltipLine;
      while (std::getline(tooltipLines, tooltipLine))
      {
        const float lineWidth = ImGui::CalcTextSize(tooltipLine.c_str()).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 0.5f * (tooltipTextWidth - lineWidth));
        ImGui::TextUnformatted(tooltipLine.c_str());
      }
      ImGui::EndTooltip();

      ImGui::PopStyleVar();
    }
  }

  ImGui::End();
  ImGui::PopStyleVar();
}

//----------------------------------------------------------------------------
double vtkF3DImguiActor::GetAnimationProgressBarHeight() const
{
  const double span = this->AnimationTimeRange.second - this->AnimationTimeRange.first;
  if (this->AnimationProgressMode == AnimationProgressBarMode::NONE || span <= 0.0)
  {
    return 0.0;
  }

  const bool advanced = (this->AnimationProgressMode == AnimationProgressBarMode::ADVANCED);
  const float lineHeight = F3DStyle::FontSizeBase * this->FontScale;
  const ::ProgressBarLayout layout =
    ::ComputeProgressBarLayout(this->FontScale, advanced, lineHeight);

  // Lift the scalar bar by what's actually drawn. Advanced mode always draws the text row and
  // key frame markers, so clear the whole window plus a margin.
  if (advanced)
  {
    return layout.windowHeight + F3DStyle::GetDefaultMargin();
  }

  // Default mode paints only the filled portion, which is invisible until playback passes the start
  // of the range. Reserve no space while it is hidden, else the scalar bar floats above an empty
  // gap.
  if (this->AnimationCurrentTime <= this->AnimationTimeRange.first)
  {
    return 0.0;
  }
  return ::PROGRESS_BAR_THICKNESS;
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderConsole(bool minimal)
{
  vtkF3DImguiConsole* console = vtkF3DImguiConsole::SafeDownCast(vtkOutputWindow::GetInstance());
  console->ShowConsole(minimal);
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderConsoleBadge()
{
  vtkF3DImguiConsole* console = vtkF3DImguiConsole::SafeDownCast(vtkOutputWindow::GetInstance());
  console->ShowBadge();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::StartFrame(vtkOpenGLRenderWindow* renWin)
{
  if (ImGui::GetCurrentContext() == nullptr)
  {
    this->Initialize(renWin);
  }

  const int* size = renWin->GetSize();

  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(size[0]), static_cast<float>(size[1]));

  this->Pimpl->Initialize(renWin);

  ImGui::NewFrame();
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::EndFrame(vtkOpenGLRenderWindow* renWin)
{
  ImGui::Render();
  this->Pimpl->RenderDrawData(renWin, ImGui::GetDrawData());
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::SetDeltaTime(double time)
{
  if (ImGui::GetCurrentContext() != nullptr)
  {
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = time;
  }
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderNotifications(double currentTime)
{
  constexpr double slideUpTime = .1;
  constexpr double fadingInTime = .1;
  constexpr double fadingOutTime = .5;

  int index = 0;
  // Start the stack above the progress bar to avoid overlapping it.
  float yOffset = static_cast<float>(this->GetAnimationProgressBarHeight());

  for (const auto& [desc, value, bind, startTime, stopTime] : this->Notifications)
  {
    std::string description = desc;
    if (!value.empty())
    {
      description += ':';
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    // Mimic the style format in cheatsheet
    ImGui::PushFont(Pimpl->ExtraFonts["notiFont"]);
    constexpr float margin = F3DStyle::GetDefaultMargin();
    const ImVec2 descLineSize = ImGui::CalcTextSize(description.c_str());
    const ImVec2 valueLineSize = ImGui::CalcTextSize(value.c_str());
    const ImVec2 windowPadding = ImGui::GetStyle().WindowPadding;
    const float itemSpacingX = ImGui::GetStyle().ItemSpacing.x;
    // Increase line spacing a bit
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(itemSpacingX, 10.0f * this->FontScale));

    float windowWidth = descLineSize.x + valueLineSize.x + windowPadding.x * 2.f;
    windowWidth += value.empty() ? 0.f : itemSpacingX;

    auto keys = ::SplitBindings(bind, '+');

    if (this->BindingsVisible && !bind.empty())
    {
      windowWidth +=
        std::accumulate(keys.begin(), keys.end(), 0.0f, [&](float sum, const std::string& key)
          { return sum + this->CalcBadgeWidth(key) + itemSpacingX; });
    }

    const float windowHeight = descLineSize.y + windowPadding.y * 2.f;

    ImVec4 descTextColor = ::ColorToImVec4(this->FontColor);
    ImVec4 valueTextColor = F3DStyle::imgui::GetHighlightColor(); // Blue

    // change color for booleans
    if (value == "ON")
    {
      valueTextColor = F3DStyle::imgui::GetCompletionColor(); // Green
    }
    else if (value == "OFF")
    {
      valueTextColor = F3DStyle::imgui::GetErrorColor(); // Red
    }

    const float alphaIn = (currentTime - startTime - slideUpTime) / fadingInTime;
    const float alphaOut = (stopTime - currentTime) / fadingOutTime;
    const float alpha = std::clamp(std::min(alphaIn, alphaOut), 0.0f, 1.0f);

    descTextColor.w = alpha;
    valueTextColor.w = alpha;
    ImGui::SetNextWindowBgAlpha(alpha * this->BackdropOpacity);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav;

    const float slideUpFactor = std::clamp((currentTime - startTime) / slideUpTime, 0.0, 1.0);
    yOffset += slideUpFactor * (windowHeight + margin);

    ImVec2 position(margin, viewport->WorkSize.y - yOffset);
    ::SetupNextWindow(position, ImVec2(windowWidth, windowHeight));

    // Render each notification in separated window
    ImGui::Begin(("##notif_" + std::to_string(index)).c_str(), nullptr, flags);

    if (this->BindingsVisible && !bind.empty())
    {
      for (const std::string& key : keys)
      {
        this->RenderBadge(key, alpha);
        ImGui::SameLine();
      }
    }

    ImGui::TextColored(descTextColor, "%s", description.c_str());
    if (!value.empty())
    {
      ImGui::SameLine();
      ImGui::TextColored(valueTextColor, "%s", value.c_str());
    }

    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopFont();

    ++index;
  }
}

//----------------------------------------------------------------------------
float vtkF3DImguiActor::CalcBadgeWidth(const std::string& text)
{
  const ImVec2 textSize = ImGui::CalcTextSize(text.c_str());
  const float paddingX = F3DStyle::GetDefaultMargin() * this->FontScale;
  return textSize.x + paddingX * 2.f;
}

//----------------------------------------------------------------------------
void vtkF3DImguiActor::RenderBadge(const std::string& text, float alpha)
{
  ImDrawList* drawList = ImGui::GetWindowDrawList();

  ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 textSize = ImGui::CalcTextSize(text.c_str());

  const float paddingX = F3DStyle::GetDefaultMargin() * this->FontScale;
  const float paddingY = F3DStyle::GetDefaultMargin() * this->FontScale * 0.5f;

  const ImVec2 badgeSize = ImVec2(textSize.x + paddingX * 2.f, textSize.y + paddingY * 2.f);

  // Align badge vertically
  pos.y += (ImGui::GetTextLineHeight() - badgeSize.y) * 0.5f;

  const ImVec2 rectMin = pos;
  const ImVec2 rectMax = ImVec2(pos.x + badgeSize.x, pos.y + badgeSize.y);

  const float rounding = 4.f * this->FontScale;

  ImVec4 bindingTextColor = ::ColorToImVec4(this->FontColor);
  ImVec4 bindingRectColor = F3DStyle::imgui::GetMidColor();
  bindingTextColor.w = alpha;
  bindingRectColor.w = alpha;

  // Background
  drawList->AddRectFilled(
    rectMin, rectMax, ImGui::ColorConvertFloat4ToU32(bindingRectColor), rounding);

  // Text
  const ImVec2 textPos = ImVec2(pos.x + paddingX, pos.y + paddingY);

  drawList->AddText(textPos, ImGui::ColorConvertFloat4ToU32(bindingTextColor), text.c_str());

  // Advance layout cursor
  ImGui::Dummy(badgeSize);
}
