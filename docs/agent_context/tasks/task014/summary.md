---
task_id: task014
type: summary
status: implemented
from: coder
to: reviewer
revision: 1
---
# 从 SW 装配实例生成分层和汇总物料清单

## 改动

- `payload/usr/share/f3d-clip/sw_convert.py`
  - 新增 `build_bom()`、`write_bom()`、`emit_assembly_bom()`，在 `convert_assembly()` 成功写出 glTF 及现有外观/材料产物后，额外生成与 `sw.gltf` 同目录的 `sw.bom.json`（`target.with_suffix(".bom.json")`，UTF-8）。
  - 实现留在 `sw_convert.py` 内，现有场景缓存键已包含该文件内容，因此缓存失效自动覆盖 BOM 逻辑。
  - 只读取 `read_occurrences()` 的树、已有的 `part_files`（`catalog.files` 或 `index_part_files()` 结果）、`leaf_mesh_key` 和 `catalog.records`，不再次扫描目录、不重新提取材料，也不调用会向 `catalog.issues` 追加记录的 `for_occurrence()`/`for_object()`/`record()`。
  - BOM 生成用 `try/except Exception` 包裹并输出到 stderr，失败不阻止正常打开；写入用同目录 `tempfile.NamedTemporaryFile(delete=False, prefix=..., suffix=".tmp")` 独占创建临时文件后 `os.replace()`，任何失败仅清理本次自己创建的临时文件，不覆盖其他临时文件。
  - 未改变 glTF、外观、材料、位姿、进度阶段或几何输出。禁用外观时仍生成结构与配置，材料与密度为 `null`。
  - 修复 `read_occurrences()`：带子项的装配节点也把已解析的 `windows_path.name` 与 `configuration` 传给 `Occurrence`（此前 EGA 的 50 个子装配文件与配置为空）；缓存恢复入口 `read_cached_tree()` 维持原逻辑。
- `scripts/test_sw_bom.py`
  - 纯合成测试，不读取真实样件或用户目录。

## JSON schema（schema = 1）

顶层：

```json
{
  "schema": 1,
  "source": "原始装配文件名.SLDASM",
  "rows": [],
  "flat": []
}
```

- `source` 仅包含原始文件名，不含目录或绝对路径。
- `rows`：对 `read_occurrences()` 树稳定先序遍历得到的节点行，不包含根节点，按层级顺序排列。
- `flat`：只汇总叶零件，不包含装配节点；按零件身份与配置汇总，顺序按首次出现。

`rows` 每项字段：

| 字段 | 含义 |
|---|---|
| `depth` | 顶层出现为 0，子装配子项逐级加 1 |
| `name` | 出现名原文（保留中文及 `-123` 等显示后缀） |
| `path` | 相对出现路径，用 `/` 连接，不含根节点 |
| `filename` | 引用文件名原文；装配节点与空引用为空字符串；缓存恢复节点保留已解析显示名但状态标明身份不可靠 |
| `configuration` | 引用配置原文 |
| `kind` | `"assembly"` 或 `"part"` |
| `quantity` | 树中每次出现恒为 1，不向子装配重复累计 |
| `missing_geometry` | 该出现是否缺少已提取几何：零件为 0 或 1；装配行固定为 0 |
| `material` | 已提取材料名原文或 `null` |
| `density` | 有效正有限数值（kg/m³）或 `null`，不把缺失/非法值写为 0 |
| `status` | 状态见下表 |

`flat` 每项字段：`name`、`path`、`filename`、`configuration`、`kind`（恒为 `"part"`）、`quantity`、`missing_geometry`、`material`、`density`、`status`。

- `flat` 的 `missing_geometry` 为该组内无几何叶子数，整数且 0 ≤ `missing_geometry` ≤ `quantity`；即使状态为 `identity_unverified`/`ambiguous_reference`/`reference_missing`，也如实统计未提取几何的叶子，不被状态遮住。
- `flat` 的 `name`/`path`：仅无法聚合的按实例隔离项（`identity_unverified`、`ambiguous_reference`，`quantity` 恒为 1）填入原始出现名与相对路径，便于在文件名缺失时区分实例；已汇总的正常组统一为空字符串，不复用第一个实例的路径。
- `flat` 顺序按组首次出现，直接使用保持插入顺序的 `dict.values()`。

## 状态语义

| `status` | 语义 |
|---|---|
| `ok` | 叶零件身份唯一匹配，已加载几何且材料名已知；装配节点表示层级已解析 |
| `material_unknown` | 叶零件已加载几何，但材料记录缺失或无材料名（含禁用外观） |
| `geometry_missing` | 叶零件引用文件唯一匹配且身份已知，但未成功提取几何 |
| `reference_missing` | 当前目录中找不到引用文件；文件名与配置已知时可按引用名与配置（不区分大小写）合并 |
| `ambiguous_reference` | 同名引用文件有多个候选；按实例隔离，不合并 |
| `identity_unverified` | 空引用或缓存恢复节点无可靠文件身份；按实例隔离，不合并 |

聚合状态的优先级为 `ambiguous_reference` > `reference_missing` > `identity_unverified` > `geometry_missing` > `material_unknown` > `ok`；后两类回退只在可合并的同一唯一文件/配置组内出现。

## 聚合与边界规则

- 树中每个节点 `quantity` 为 1；`flat` 只统计 `kind == "part"` 的叶出现，因此装配行不入汇总，单零件多体/多 primitive 也只按一次出现计数。
- 唯一匹配文件且配置相同（文件名与配置均不区分大小写）的叶零件合并，使用匹配到的单个文件名与配置。
- 缺失引用但文件名与配置已知时，按引用文件名与配置（不区分大小写）合并并标为 `reference_missing`。
- 同名歧义、空引用、缓存恢复无可靠身份（`cache_source` 非空）均按出现实例隔离，不按显示名、mesh id、共享几何键或去掉 `-123` 名称合并。
- 密度只接受正有限数值或可解析为正有限数值的字符串；缺失、非数字、0、负数、NaN、无穷和布尔值均为 `null`。
- 输出 `ensure_ascii=False`，保留中文名称、路径与材料原文；所有路径字段均为相对出现路径或原始文件名，不写绝对路径。

## 验证

按任务要求未在本地构建或运行测试，待 Codex 独立对照验收。

## 已知限制

- 范围仅限当前 OpenSW 解析出的可见组件；不覆盖隐藏、压缩、采购属性或 CAD 编辑状态。
- 材料与密度只来自已存在的外观提取记录；禁用外观、仅模式 A 未加载外观或缓存恢复节点显示 `material_unknown`/`identity_unverified`。
- 当前 `read_occurrences()` 会跳过完全无法解析的外部装配引用，因此 `reference_missing` 主要表示已解析叶零件在当前目录缺失文件。
- `flat` 是显示几何层级的实例数量汇总，不是可编辑 CAD 的持久标识或采购系统物料编码。
