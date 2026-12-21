#ifndef F3DBillOfMaterials_h
#define F3DBillOfMaterials_h

#include <filesystem>
#include <string>
#include <vector>

// Read-only access to the SolidWorks bill of materials written next to a glTF
// model (sw.bom.json, schema 1). Nothing here modifies the source model or the
// BOM document; CSV export is a one-way serialization for spreadsheets and UI.
namespace F3DBillOfMaterials
{
struct Row
{
  int Depth = 0;
  bool IsAssembly = false;
  std::string Name;
  std::string Path;
  std::string Filename;
  std::string Configuration;
  std::string Material;
  bool HasMaterial = false;
  double Density = 0.0;
  bool HasDensity = false;
  int Quantity = 0;
  int MissingGeometry = 0;
  std::string Status;
};

struct Document
{
  int Schema = 0;
  std::string Source;
  std::vector<Row> Rows;
  std::vector<Row> Flat;
};

struct Table
{
  std::vector<std::string> Columns;
  std::vector<std::vector<std::string>> Rows;
};

std::filesystem::path PathFromUtf8(const std::string& utf8);
std::string PathToUtf8(const std::filesystem::path& path);
std::filesystem::path SiblingBomPath(const std::filesystem::path& modelPath);

bool LoadFile(const std::filesystem::path& bomPath, Document& document, std::string& error);
bool LoadForModel(const std::filesystem::path& modelPath, Document& document, std::string& error);

Table MakeTable(const Document& document, bool flat);
std::string SerializeCsv(const Document& document, bool flat);
bool WriteCsv(
  const Document& document, bool flat, const std::filesystem::path& csvPath, std::string& error);
}

#endif
