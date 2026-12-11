#ifndef F3DLocalization_h
#define F3DLocalization_h

#include <map>
#include <string>
#include <string_view>

namespace F3DLocalization
{
// Translate display text only. Command names, option keys and binding groups
// keep their upstream identifiers for scripts and statefile compatibility.
inline std::string Chinese(std::string_view text)
{
  static const std::map<std::string_view, std::string_view> labels = { { "Scene", "场景" },
    { "Camera", "视图" }, { "Others", "其他" }, { "Rendering", "渲染" }, { "Animation", "动画" },
    { "Color mode", "着色方式" }, { "Color array", "颜色数据" }, { "Color component", "颜色分量" },
    { "Verbose level", "日志级别" }, { "Add files to the scene", "向场景添加文件" },
    { "Ambient occlusion", "环境遮蔽" }, { "Anti-aliasing", "抗锯齿" }, { "Armature", "骨架" },
    { "Blending", "透明混合" }, { "Cheatsheet", "快捷键说明" }, { "Clipping plane", "剖面工具" },
    { "Clipping axis", "剖切轴" }, { "Clipping offset", "剖切位置" }, { "Console", "控制台" },
    { "Decrease lights intensity", "降低灯光亮度" }, { "Decrease opacity", "降低不透明度" },
    { "Filename", "文件名" }, { "Focus selection", "聚焦选中零件" }, { "Front View camera", "前视图" },
    { "HDRI ambient lighting", "环境光照" }, { "HDRI filename", "环境贴图文件名" },
    { "Increase lights intensity", "提高灯光亮度" }, { "Increase opacity", "提高不透明度" },
    { "Interaction style", "鼠标操作方式" }, { "Isometric View camera", "等轴测视图" },
    { "Metadata", "模型信息" }, { "Minimal console", "简易控制台" },
    { "Normal glyphs", "法向箭头" }, { "Orthographic Projection", "正交投影" },
    { "Play/Pause animation backward if any", "反向播放／暂停动画" },
    { "Play/Pause animation if any", "播放／暂停动画" }, { "Point sprites", "点显示方式" },
    { "Raytracing rendering", "光线追踪" },
    { "Reset camera to initial parameters", "恢复初始视图" }, { "Right View camera", "右视图" },
    { "Rotate camera down", "视图向下旋转" }, { "Rotate camera left", "视图向左旋转" },
    { "Rotate camera right", "视图向右旋转" }, { "Rotate camera up", "视图向上旋转" },
    { "Scene hierarchy", "装配树" }, { "Set scene up direction to +Y", "设置 Y 轴向上" },
    { "Set scene up direction to +Z", "设置 Z 轴向上" }, { "Skybox mode", "环境背景" },
    { "Stop the interactor", "退出查看器" }, { "Toggle axes display", "坐标轴" },
    { "Toggle axes grid display", "坐标网格" }, { "Toggle edges display", "边线" },
    { "Toggle grid display", "地面网格" }, { "Toggle tone mapping", "色调映射" },
    { "Top View camera", "俯视图" }, { "Volume rendering", "体积渲染" },
    { "Measurement tools", "测量工具" }, { "ON", "开启" }, { "OFF", "关闭" }, { "Unset", "未设置" },
    { "none", "关闭" }, { "material", "原始材质" }, { "direct", "直接颜色" },
    { "scivis", "数据着色" }, { "default", "默认" }, { "trackball", "轨迹球" }, { "2d", "二维" },
    { "enabled", "显示" }, { "disabled", "隐藏" }, { "blurred", "模糊" }, { "x", "X" },
    { "y", "Y" }, { "z", "Z" } };
  const auto found = labels.find(text);
  return std::string(found == labels.end() ? text : found->second);
}

inline std::string ModelLabel(std::string text)
{
  for (const auto& [suffix, display] :
    { std::pair{ " [mesh]", " [网格]" }, std::pair{ " [missing geometry]", " [缺少几何]" } })
  {
    if (text.ends_with(suffix))
    {
      text.replace(text.size() - std::string_view(suffix).size(), std::string::npos, display);
      break;
    }
  }
  return text;
}
}
#endif
