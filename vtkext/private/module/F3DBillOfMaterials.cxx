#include "F3DBillOfMaterials.h"

#include <vtk_nlohmannjson.h>

#include VTK_NLOHMANN_JSON(json.hpp)

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <new>
#include <sstream>
#include <system_error>
#include <utility>

namespace F3DBillOfMaterials
{
namespace
{
namespace fs = std::filesystem;

constexpr std::size_t MaxBomBytes = 16 * 1024 * 1024;
constexpr std::size_t MaxRows = 100000;
constexpr std::size_t MaxStringBytes = 1024 * 1024;
constexpr int MaxDepth = 128;

struct NestingTooDeep : std::exception
{
};

bool IsKnownStatus(const std::string& status)
{
  return status == "ok" || status == "material_unknown" || status == "geometry_missing" ||
    status == "reference_missing" || status == "ambiguous_reference" ||
    status == "identity_unverified";
}

const nlohmann::json* FindField(
  const nlohmann::json& object, const char* key, const std::string& where, std::string& error)
{
  if (!object.is_object())
  {
    error = where + " 必须是对象";
    return nullptr;
  }
  const auto it = object.find(key);
  if (it == object.end())
  {
    error = where + " 缺少字段 " + key;
    return nullptr;
  }
  return &(*it);
}

bool ReadString(const nlohmann::json& object, const char* key, const std::string& where,
  std::string& value, std::string& error)
{
  const nlohmann::json* field = FindField(object, key, where, error);
  if (!field)
  {
    return false;
  }
  if (!field->is_string())
  {
    error = where + " 字段 " + key + " 必须是字符串";
    return false;
  }
  value = field->get<std::string>();
  if (value.size() > MaxStringBytes)
  {
    error = where + " 字段 " + key + " 过长";
    return false;
  }
  return true;
}

bool ReadNullableString(const nlohmann::json& object, const char* key, const std::string& where,
  std::string& value, bool& has, std::string& error)
{
  const nlohmann::json* field = FindField(object, key, where, error);
  if (!field)
  {
    return false;
  }
  if (field->is_null())
  {
    value.clear();
    has = false;
    return true;
  }
  if (!field->is_string())
  {
    error = where + " 字段 " + key + " 必须是字符串或 null";
    return false;
  }
  value = field->get<std::string>();
  if (value.size() > MaxStringBytes)
  {
    error = where + " 字段 " + key + " 过长";
    return false;
  }
  has = true;
  return true;
}

bool ReadInt(const nlohmann::json& object, const char* key, const std::string& where,
  long long minValue, long long maxValue, int& value, std::string& error)
{
  const nlohmann::json* field = FindField(object, key, where, error);
  if (!field)
  {
    return false;
  }
  if (!field->is_number_integer())
  {
    error = where + " 字段 " + key + " 必须是整数";
    return false;
  }
  if (field->is_number_unsigned() &&
    field->get<unsigned long long>() > static_cast<unsigned long long>(maxValue))
  {
    error = where + " 字段 " + key + " 超出范围";
    return false;
  }
  long long number = 0;
  if (field->is_number_unsigned())
  {
    number = static_cast<long long>(field->get<unsigned long long>());
  }
  else
  {
    number = field->get<long long>();
  }
  if (number < minValue || number > maxValue)
  {
    error = where + " 字段 " + key + " 超出范围";
    return false;
  }
  value = static_cast<int>(number);
  return true;
}

bool ReadDensity(const nlohmann::json& object, const std::string& where, double& value, bool& has,
  std::string& error)
{
  const nlohmann::json* field = FindField(object, "density", where, error);
  if (!field)
  {
    return false;
  }
  if (field->is_null())
  {
    value = 0.0;
    has = false;
    return true;
  }
  if (!field->is_number())
  {
    error = where + " 字段 density 必须是数字或 null";
    return false;
  }
  const double number = field->get<double>();
  if (!std::isfinite(number) || number <= 0.0)
  {
    error = where + " 字段 density 必须是正有限数值或 null";
    return false;
  }
  value = number;
  has = true;
  return true;
}

bool ParseRow(const nlohmann::json& item, bool flat, int index, Row& row, std::string& error)
{
  const std::string where = std::string(flat ? "flat[" : "rows[") + std::to_string(index) + "]";
  if (!item.is_object())
  {
    error = where + " 必须是对象";
    return false;
  }
  std::string kind;
  if (!ReadString(item, "kind", where, kind, error))
  {
    return false;
  }
  if (kind != "assembly" && kind != "part")
  {
    error = where + " 字段 kind 非法";
    return false;
  }
  if (flat && kind != "part")
  {
    error = where + " 的 kind 必须是 part";
    return false;
  }
  row.IsAssembly = kind == "assembly";
  if (!flat && !ReadInt(item, "depth", where, 0, MaxDepth, row.Depth, error))
  {
    return false;
  }
  if (!ReadString(item, "name", where, row.Name, error) ||
    !ReadString(item, "path", where, row.Path, error) ||
    !ReadString(item, "filename", where, row.Filename, error) ||
    !ReadString(item, "configuration", where, row.Configuration, error))
  {
    return false;
  }
  if (!ReadInt(item, "quantity", where, 1, 1000000000, row.Quantity, error))
  {
    return false;
  }
  if (!flat && row.Quantity != 1)
  {
    error = where + " 字段 quantity 必须为 1";
    return false;
  }
  if (!ReadInt(item, "missing_geometry", where, 0, row.Quantity, row.MissingGeometry, error))
  {
    return false;
  }
  if (row.IsAssembly && row.MissingGeometry != 0)
  {
    error = where + " 装配行 missing_geometry 必须为 0";
    return false;
  }
  if (!ReadNullableString(item, "material", where, row.Material, row.HasMaterial, error) ||
    !ReadDensity(item, where, row.Density, row.HasDensity, error) ||
    !ReadString(item, "status", where, row.Status, error))
  {
    return false;
  }
  if (!IsKnownStatus(row.Status))
  {
    error = where + " 字段 status 非法: " + row.Status;
    return false;
  }
  return true;
}

bool ValidateDocument(const nlohmann::json& root, Document& document, std::string& error)
{
  int schema = 0;
  if (!ReadInt(root, "schema", "物料清单", 1, 1000000, schema, error))
  {
    return false;
  }
  if (schema != 1)
  {
    error = "不支持的物料清单 schema 版本: " + std::to_string(schema);
    return false;
  }
  if (!ReadString(root, "source", "物料清单", document.Source, error))
  {
    return false;
  }
  const auto readArray = [&](const char* key, std::vector<Row>& rows, bool flat) -> bool
  {
    const nlohmann::json* field = FindField(root, key, "物料清单", error);
    if (!field)
    {
      return false;
    }
    if (!field->is_array())
    {
      error = std::string("物料清单字段 ") + key + " 必须是数组";
      return false;
    }
    if (field->size() > MaxRows)
    {
      error = std::string("物料清单字段 ") + key + " 条目过多";
      return false;
    }
    rows.reserve(field->size());
    int previousDepth = -1;
    for (std::size_t i = 0; i < field->size(); ++i)
    {
      Row row;
      if (!ParseRow((*field)[i], flat, static_cast<int>(i), row, error))
      {
        return false;
      }
      if (!flat)
      {
        if (i == 0 && row.Depth != 0)
        {
          error = "rows[0] 的 depth 必须为 0";
          return false;
        }
        if (previousDepth >= 0 && row.Depth > previousDepth + 1)
        {
          error = "rows[" + std::to_string(i) + "] 的 depth 跳级";
          return false;
        }
        previousDepth = row.Depth;
      }
      rows.push_back(std::move(row));
    }
    return true;
  };
  if (!readArray("rows", document.Rows, false) || !readArray("flat", document.Flat, true))
  {
    return false;
  }
  document.Schema = schema;
  return true;
}

std::string FormatDouble(double value)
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

bool NeedsFormulaGuard(const std::string& value)
{
  if (value.empty())
  {
    return false;
  }
  const char first = value[0];
  if (first == '\t' || first == '\r' || first == '\n')
  {
    return true;
  }
  std::size_t i = 0;
  while (i < value.size() &&
    (value[i] == ' ' || value[i] == '\t' || value[i] == '\r' || value[i] == '\n'))
  {
    ++i;
  }
  if (i >= value.size())
  {
    return false;
  }
  const char c = value[i];
  return c == '=' || c == '+' || c == '-' || c == '@';
}

bool IsNumericColumn(const std::string& column)
{
  return column == "层级" || column == "数量" || column == "缺失几何" || column == "密度 (kg/m³)";
}

std::string EscapeCsvCell(std::string value, bool formulaSafe)
{
  if (formulaSafe && NeedsFormulaGuard(value))
  {
    value.insert(value.begin(), '\'');
  }
  bool needsQuote = false;
  for (const char c : value)
  {
    if (c == ',' || c == '"' || c == '\r' || c == '\n')
    {
      needsQuote = true;
      break;
    }
  }
  if (!needsQuote && !value.empty() &&
    (value.front() == ' ' || value.front() == '\t' || value.back() == ' ' || value.back() == '\t'))
  {
    needsQuote = true;
  }
  if (!needsQuote)
  {
    return value;
  }
  std::string quoted;
  quoted.reserve(value.size() + 2);
  quoted.push_back('"');
  for (const char c : value)
  {
    if (c == '"')
    {
      quoted.push_back('"');
    }
    quoted.push_back(c);
  }
  quoted.push_back('"');
  return quoted;
}

bool HasCsvExtension(const fs::path& csvPath)
{
  const std::string name = PathToUtf8(csvPath.filename());
  if (name.size() <= 4)
  {
    return false;
  }
  std::string extension;
  extension.reserve(4);
  for (std::size_t i = name.size() - 4; i < name.size(); ++i)
  {
    char c = name[i];
    if (c >= 'A' && c <= 'Z')
    {
      c = static_cast<char>(c - 'A' + 'a');
    }
    extension.push_back(c);
  }
  return extension == ".csv";
}
}

std::filesystem::path PathFromUtf8(const std::string& utf8)
{
  const auto* begin = reinterpret_cast<const char8_t*>(utf8.data());
  return fs::path(begin, begin + utf8.size());
}

std::string PathToUtf8(const std::filesystem::path& path)
{
  const std::u8string value = path.u8string();
  return std::string(reinterpret_cast<const char*>(value.data()), value.size());
}

std::filesystem::path SiblingBomPath(const std::filesystem::path& modelPath)
{
  return modelPath.parent_path() / PathFromUtf8(PathToUtf8(modelPath.stem()) + ".bom.json");
}

bool LoadFile(const std::filesystem::path& bomPath, Document& document, std::string& error)
{
  error.clear();
  const std::string display = PathToUtf8(bomPath.filename());
  std::error_code ec;
  const fs::file_status status = fs::status(bomPath, ec);
  if (ec || !fs::exists(status))
  {
    error = "未找到物料清单文件: " + display;
    return false;
  }
  if (!fs::is_regular_file(status))
  {
    error = "物料清单路径不是普通文件: " + display;
    return false;
  }
  const std::uintmax_t fileSize = fs::file_size(bomPath, ec);
  if (ec)
  {
    error = "无法读取物料清单文件大小: " + display;
    return false;
  }
  if (fileSize > MaxBomBytes)
  {
    error = "物料清单文件过大: " + display;
    return false;
  }
  std::string bytes(static_cast<std::size_t>(fileSize), '\0');
  {
    std::ifstream stream(bomPath, std::ios::binary);
    if (!stream)
    {
      error = "无法打开物料清单文件: " + display;
      return false;
    }
    if (!bytes.empty())
    {
      stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      if (stream.gcount() != static_cast<std::streamsize>(bytes.size()))
      {
        error = "读取物料清单文件失败: " + display;
        return false;
      }
    }
  }
  try
  {
    const auto guard = [](int depth, nlohmann::json::parse_event_t, nlohmann::json&)
    {
      if (depth > 16)
      {
        throw NestingTooDeep{};
      }
      return true;
    };
    nlohmann::json root;
    try
    {
      root = nlohmann::json::parse(bytes.begin(), bytes.end(), guard);
    }
    catch (const NestingTooDeep&)
    {
      error = "物料清单 JSON 嵌套过深: " + display;
      return false;
    }
    Document result;
    if (!ValidateDocument(root, result, error))
    {
      error = "物料清单数据无效 (" + display + "): " + error;
      return false;
    }
    document = std::move(result);
  }
  catch (const nlohmann::json::exception& ex)
  {
    error = "物料清单 JSON 解析失败 (" + display + "): " + ex.what();
    return false;
  }
  catch (const std::bad_alloc&)
  {
    error = "物料清单文件过大: " + display;
    return false;
  }
  return true;
}

bool LoadForModel(const std::filesystem::path& modelPath, Document& document, std::string& error)
{
  return LoadFile(SiblingBomPath(modelPath), document, error);
}

Table MakeTable(const Document& document, bool flat)
{
  Table table;
  if (flat)
  {
    table.Columns = { "类型", "名称", "文件", "配置", "数量", "缺失几何", "材料", "密度 (kg/m³)",
      "状态", "路径" };
  }
  else
  {
    table.Columns = { "层级", "类型", "名称", "文件", "配置", "数量", "缺失几何", "材料",
      "密度 (kg/m³)", "状态", "路径" };
  }
  const std::vector<Row>& rows = flat ? document.Flat : document.Rows;
  table.Rows.reserve(rows.size());
  for (const Row& row : rows)
  {
    std::vector<std::string> cells;
    cells.reserve(table.Columns.size());
    if (!flat)
    {
      cells.push_back(std::to_string(row.Depth));
    }
    cells.push_back(row.IsAssembly ? "assembly" : "part");
    cells.push_back(row.Name);
    cells.push_back(row.Filename);
    cells.push_back(row.Configuration);
    cells.push_back(std::to_string(row.Quantity));
    cells.push_back(std::to_string(row.MissingGeometry));
    cells.push_back(row.HasMaterial ? row.Material : std::string());
    cells.push_back(row.HasDensity ? FormatDouble(row.Density) : std::string());
    cells.push_back(row.Status);
    cells.push_back(row.Path);
    table.Rows.push_back(std::move(cells));
  }
  return table;
}

std::string SerializeCsv(const Document& document, bool flat)
{
  const Table table = MakeTable(document, flat);
  std::string output = "\xEF\xBB\xBF";
  const auto appendRow = [&](const std::vector<std::string>& cells, bool header)
  {
    for (std::size_t i = 0; i < cells.size(); ++i)
    {
      if (i > 0)
      {
        output.push_back(',');
      }
      const bool numeric = !header && IsNumericColumn(table.Columns[i]);
      output += EscapeCsvCell(cells[i], !numeric);
    }
    output += "\r\n";
  };
  appendRow(table.Columns, true);
  for (const std::vector<std::string>& row : table.Rows)
  {
    appendRow(row, false);
  }
  return output;
}

bool WriteCsv(
  const Document& document, bool flat, const std::filesystem::path& csvPath, std::string& error)
{
  error.clear();
  if (csvPath.empty() || !HasCsvExtension(csvPath))
  {
    error = "导出路径必须是 .csv 文件";
    return false;
  }
  const std::string content = SerializeCsv(document, flat);
  std::FILE* file = nullptr;
#ifdef _WIN32
  file = ::_wfopen(csvPath.c_str(), L"wbx");
#else
  file = std::fopen(csvPath.c_str(), "wbx");
#endif
  if (!file)
  {
    const std::string display = PathToUtf8(csvPath.filename());
    std::error_code ec;
    if (fs::exists(csvPath, ec))
    {
      error = "目标文件已存在，拒绝覆盖: " + display;
    }
    else
    {
      error = "无法创建 CSV 文件: " + display + " (" + std::strerror(errno) + ")";
    }
    return false;
  }
  bool ok = std::fwrite(content.data(), 1, content.size(), file) == content.size();
  if (std::fclose(file) != 0)
  {
    ok = false;
  }
  if (!ok)
  {
    std::error_code ec;
    const bool removed = fs::remove(csvPath, ec);
    const std::string display = PathToUtf8(csvPath.filename());
    if (removed && !ec)
    {
      error = "写入 CSV 文件失败，已清理新建文件: " + display;
    }
    else
    {
      error = "写入 CSV 文件失败，且未能清理新建文件 (" +
        (ec ? ec.message() : std::string("文件未被删除")) + "): " + display;
    }
    return false;
  }
  return true;
}
}
