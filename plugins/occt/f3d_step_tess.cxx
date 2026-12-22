#include <BRepAdaptor_Curve.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_FormatVersion.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Circ.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
struct BodyMesh
{
  std::vector<float> Vertices;
  std::vector<uint32_t> Indices;
  std::vector<std::array<double, 9>> Circles;
  TopoDS_Shape Shape;
};

void CollectFaces(const TopoDS_Shape& shape, BodyMesh& out)
{
  for (TopExp_Explorer exp(shape, TopAbs_FACE); exp.More(); exp.Next())
  {
    const TopoDS_Face& face = TopoDS::Face(exp.Current());
    TopLoc_Location loc;
    Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
    if (tri.IsNull() || tri->NbNodes() <= 0 || tri->NbTriangles() <= 0)
    {
      continue;
    }

    const gp_Trsf trsf = loc.Transformation();
    const uint32_t base = static_cast<uint32_t>(out.Vertices.size() / 3);
    const int nNodes = tri->NbNodes();
    out.Vertices.reserve(out.Vertices.size() + static_cast<size_t>(nNodes) * 3);
    for (int i = 1; i <= nNodes; ++i)
    {
      gp_Pnt p = tri->Node(i).Transformed(trsf);
      out.Vertices.push_back(static_cast<float>(p.X()));
      out.Vertices.push_back(static_cast<float>(p.Y()));
      out.Vertices.push_back(static_cast<float>(p.Z()));
    }

    const bool reversed = (face.Orientation() == TopAbs_REVERSED);
    const int nTris = tri->NbTriangles();
    out.Indices.reserve(out.Indices.size() + static_cast<size_t>(nTris) * 3);
    for (int i = 1; i <= nTris; ++i)
    {
      int n1 = 0, n2 = 0, n3 = 0;
      tri->Triangle(i).Get(n1, n2, n3);
      if (reversed)
      {
        std::swap(n2, n3);
      }
      out.Indices.push_back(base + static_cast<uint32_t>(n1 - 1));
      out.Indices.push_back(base + static_cast<uint32_t>(n2 - 1));
      out.Indices.push_back(base + static_cast<uint32_t>(n3 - 1));
    }
  }
}

bool AppendCircleRow(const gp_Circ& circle, BodyMesh& out)
{
  const double radius = circle.Radius();
  if (!std::isfinite(radius) || radius <= 0.0)
  {
    return false;
  }
  const gp_Pnt c = circle.Location();
  const gp_Pnt u = c.Translated(gp_Vec(circle.XAxis().Direction()) * radius);
  const gp_Pnt v = c.Translated(gp_Vec(circle.YAxis().Direction()) * radius);
  const std::array<double, 9> row = { c.X(), c.Y(), c.Z(), u.X(), u.Y(), u.Z(), v.X(), v.Y(),
    v.Z() };
  for (const double value : row)
  {
    if (!std::isfinite(value))
    {
      return false;
    }
  }
  out.Circles.push_back(row);
  return true;
}

bool IsFinite(double x, double y, double z)
{
  return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

bool TryAppendSegmentedCircle(
  const TopoDS_Wire& wire, TopTools_IndexedMapOfShape& usedEdges, BodyMesh& out)
{
  constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
  constexpr double kAngleTol = 1e-6;
  if (!BRep_Tool::IsClosed(wire))
  {
    return false;
  }
  int totalEdges = 0;
  for (TopExp_Explorer exp(wire, TopAbs_EDGE); exp.More(); exp.Next())
  {
    ++totalEdges;
  }
  if (totalEdges < 2)
  {
    return false;
  }

  std::vector<TopoDS_Edge> edges;
  std::vector<TopoDS_Vertex> starts;
  TopTools_IndexedMapOfShape seen;
  for (BRepTools_WireExplorer we(wire); we.More(); we.Next())
  {
    const TopoDS_Edge& edge = we.Current();
    const TopoDS_Vertex start = we.CurrentVertex();
    if (edge.IsNull() || start.IsNull() || seen.FindIndex(edge) != 0 ||
      usedEdges.FindIndex(edge) != 0)
    {
      return false;
    }
    seen.Add(edge);
    edges.push_back(edge);
    starts.push_back(start);
  }
  if (static_cast<int>(edges.size()) != totalEdges)
  {
    return false;
  }

  bool haveCircle = false;
  gp_Circ reference;
  gp_Dir normal0;
  double tol = 0.0;
  double totalSpan = 0.0;
  for (size_t i = 0; i < edges.size(); ++i)
  {
    const TopoDS_Edge& edge = edges[i];
    const TopoDS_Vertex& start = starts[i];
    const TopoDS_Vertex& end = starts[(i + 1) % edges.size()];
    const TopAbs_Orientation orientation = edge.Orientation();
    if (BRep_Tool::Degenerated(edge) ||
      (orientation != TopAbs_FORWARD && orientation != TopAbs_REVERSED))
    {
      return false;
    }
    const bool forward = orientation == TopAbs_FORWARD;
    const TopoDS_Vertex firstV = TopExp::FirstVertex(edge, Standard_True);
    const TopoDS_Vertex lastV = TopExp::LastVertex(edge, Standard_True);
    if (firstV.IsNull() || lastV.IsNull() || firstV.IsSame(lastV) || !firstV.IsSame(start) ||
      !lastV.IsSame(end))
    {
      return false;
    }

    BRepAdaptor_Curve curve(edge);
    if (curve.GetType() != GeomAbs_Circle)
    {
      return false;
    }
    const double first = curve.FirstParameter();
    const double last = curve.LastParameter();
    const double span = last - first;
    if (!std::isfinite(first) || !std::isfinite(last) || !(span > kAngleTol) ||
      !(span < kTwoPi - kAngleTol))
    {
      return false;
    }
    const gp_Circ circle = curve.Circle();
    const gp_Pnt center = circle.Location();
    const double radius = circle.Radius();
    const gp_Dir axis = circle.Axis().Direction();
    if (!std::isfinite(radius) || radius <= 0.0 || !IsFinite(center.X(), center.Y(), center.Z()) ||
      !IsFinite(axis.X(), axis.Y(), axis.Z()))
    {
      return false;
    }
    gp_Dir normal = axis;
    if (!forward)
    {
      normal.Reverse();
    }
    if (!haveCircle)
    {
      reference = circle;
      normal0 = normal;
      tol = 1e-7 * std::max(1.0, radius);
      haveCircle = true;
    }
    else if (!(center.Distance(reference.Location()) <= tol) ||
      !(std::abs(radius - reference.Radius()) <= tol) || !normal.IsEqual(normal0, 1e-7))
    {
      return false;
    }
    const gp_Pnt pStart = curve.Value(forward ? first : last);
    const gp_Pnt pEnd = curve.Value(forward ? last : first);
    if (!(pStart.Distance(BRep_Tool::Pnt(start)) <= tol) ||
      !(pEnd.Distance(BRep_Tool::Pnt(end)) <= tol))
    {
      return false;
    }
    totalSpan += span;
    if (!(totalSpan <= kTwoPi + kAngleTol))
    {
      return false;
    }
  }
  if (!haveCircle || !(std::abs(totalSpan - kTwoPi) <= kAngleTol) ||
    !AppendCircleRow(reference, out))
  {
    return false;
  }
  for (const TopoDS_Edge& edge : edges)
  {
    usedEdges.Add(edge);
  }
  return true;
}

void CollectCircles(const TopoDS_Shape& shape, BodyMesh& out)
{
  const double twoPi = 2.0 * std::acos(-1.0);
  TopTools_IndexedMapOfShape edges;
  TopExp::MapShapes(shape, TopAbs_EDGE, edges);
  for (int i = 1; i <= edges.Extent(); ++i)
  {
    const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
    if (BRep_Tool::Degenerated(edge) || !BRep_Tool::IsClosed(edge))
    {
      continue;
    }
    try
    {
      BRepAdaptor_Curve curve(edge);
      if (curve.GetType() != GeomAbs_Circle)
      {
        continue;
      }
      const double first = curve.FirstParameter();
      const double last = curve.LastParameter();
      if (!std::isfinite(first) || !std::isfinite(last) || std::abs(last - first - twoPi) > 1e-9)
      {
        continue;
      }
      const gp_Circ circle = curve.Circle();
      AppendCircleRow(circle, out);
    }
    catch (const Standard_Failure&)
    {
      // Some imported edges only expose a p-curve. Mesh fallback, no circle metadata.
    }
  }

  // Adjacent faces can share a wire or reference the same set of arcs in different wires.
  TopTools_IndexedMapOfShape usedEdges;
  TopTools_IndexedMapOfShape wires;
  TopExp::MapShapes(shape, TopAbs_WIRE, wires);
  for (int i = 1; i <= wires.Extent(); ++i)
  {
    try
    {
      TryAppendSegmentedCircle(TopoDS::Wire(wires(i)), usedEdges, out);
    }
    catch (const Standard_Failure&)
    {
      // Unreadable topology only drops optional metadata, never the display mesh.
    }
  }
}

std::filesystem::path BrepSidecarPath(const std::string& outputPath)
{
  std::filesystem::path path(outputPath);
  path.replace_extension(".brep");
  return path;
}

std::string SerializeBrep(const TopoDS_Shape& shape)
{
  if (shape.IsNull())
  {
    return {};
  }
  try
  {
    std::ostringstream stream;
    BRepTools::Write(shape, stream, Standard_False, Standard_False, TopTools_FormatVersion_CURRENT);
    if (!stream)
    {
      return {};
    }
    return stream.str();
  }
  catch (const Standard_Failure&)
  {
    return {};
  }
}

bool WriteBrepSidecar(const std::string& outputPath, const std::vector<BodyMesh>& bodies)
{
  static constexpr char kBrepMagic[8] = { 'F', '3', 'D', 'B', 'R', 'E', 'P', '\0' };
  constexpr uint32_t kBrepVersion = 1;
  constexpr uint64_t kMaxPayloadBytes = 16ull * 1024ull * 1024ull;
  constexpr uint64_t kMaxTotalBytes = 64ull * 1024ull * 1024ull;
  const std::filesystem::path sidecarPath = BrepSidecarPath(outputPath);
#ifdef _WIN32
  FILE* out = _wfopen(sidecarPath.c_str(), L"wbx");
#else
  FILE* out = std::fopen(sidecarPath.string().c_str(), "wbx");
#endif
  if (!out)
  {
    return false;
  }
  const uint32_t count = static_cast<uint32_t>(bodies.size());
  bool ok = std::fwrite(kBrepMagic, 1, sizeof(kBrepMagic), out) == sizeof(kBrepMagic) &&
    std::fwrite(&kBrepVersion, 1, sizeof(kBrepVersion), out) == sizeof(kBrepVersion) &&
    std::fwrite(&count, 1, sizeof(count), out) == sizeof(count);
  uint64_t totalBytes = 0;
  for (const auto& body : bodies)
  {
    if (!ok)
    {
      break;
    }
    const std::string payload = SerializeBrep(body.Shape);
    uint32_t size = 0;
    if (payload.size() > 0 && payload.size() <= kMaxPayloadBytes &&
      payload.size() <= kMaxTotalBytes - totalBytes)
    {
      size = static_cast<uint32_t>(payload.size());
      totalBytes += size;
    }
    if (std::fwrite(&size, 1, sizeof(size), out) != sizeof(size))
    {
      ok = false;
      break;
    }
    if (size > 0 && std::fwrite(payload.data(), 1, size, out) != size)
    {
      ok = false;
      break;
    }
  }
  if (std::fclose(out) != 0)
  {
    ok = false;
  }
  return ok;
}

bool TessellateStep(const std::string& inputPath, const std::string& outputPath, double linDefl,
  double angDefl, bool writeBrep = false)
{
  STEPControl_Reader reader;
  if (reader.ReadFile(inputPath.c_str()) != IFSelect_RetDone)
  {
    std::cerr << "f3d-step-tess: failed to read " << inputPath << "\n";
    return false;
  }
  reader.TransferRoots();
  TopoDS_Shape root = reader.OneShape();
  if (root.IsNull())
  {
    std::cerr << "f3d-step-tess: empty shape in " << inputPath << "\n";
    return false;
  }

  BRepMesh_IncrementalMesh mesher(root, linDefl, Standard_True, angDefl, Standard_True);
  mesher.Perform();

  std::vector<BodyMesh> bodies;
  for (TopExp_Explorer exp(root, TopAbs_SOLID); exp.More(); exp.Next())
  {
    const TopoDS_Shape& shape = exp.Current();
    BodyMesh body;
    CollectFaces(shape, body);
    if (!body.Indices.empty())
    {
      CollectCircles(shape, body);
      body.Shape = shape;
      bodies.push_back(std::move(body));
    }
  }
  if (bodies.empty())
  {
    BodyMesh body;
    CollectFaces(root, body);
    if (!body.Indices.empty())
    {
      CollectCircles(root, body);
      body.Shape = root;
      bodies.push_back(std::move(body));
    }
  }

  std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
  if (!out)
  {
    std::cerr << "f3d-step-tess: failed to open " << outputPath << "\n";
    return false;
  }

  const uint32_t numBodies = static_cast<uint32_t>(bodies.size());
  out.write(reinterpret_cast<const char*>(&numBodies), sizeof(numBodies));
  for (const auto& body : bodies)
  {
    const uint32_t nVerts = static_cast<uint32_t>(body.Vertices.size() / 3);
    const uint32_t nIdx = static_cast<uint32_t>(body.Indices.size());
    out.write(reinterpret_cast<const char*>(&nVerts), sizeof(nVerts));
    out.write(reinterpret_cast<const char*>(&nIdx), sizeof(nIdx));
    out.write(
      reinterpret_cast<const char*>(body.Vertices.data()), body.Vertices.size() * sizeof(float));
    out.write(
      reinterpret_cast<const char*>(body.Indices.data()), body.Indices.size() * sizeof(uint32_t));
  }

  bool hasCircles = false;
  for (const auto& body : bodies)
  {
    if (!body.Circles.empty())
    {
      hasCircles = true;
      break;
    }
  }
  if (hasCircles)
  {
    static constexpr char kCircleMagic[8] = { 'F', '3', 'D', 'O', 'C', 'C', 'T', '\0' };
    constexpr uint32_t kCircleVersion = 1;
    out.write(kCircleMagic, sizeof(kCircleMagic));
    out.write(reinterpret_cast<const char*>(&kCircleVersion), sizeof(kCircleVersion));
    out.write(reinterpret_cast<const char*>(&numBodies), sizeof(numBodies));
    for (const auto& body : bodies)
    {
      const uint32_t count = static_cast<uint32_t>(body.Circles.size());
      out.write(reinterpret_cast<const char*>(&count), sizeof(count));
    }
    for (const auto& body : bodies)
    {
      for (const auto& circle : body.Circles)
      {
        out.write(reinterpret_cast<const char*>(circle.data()), 9 * sizeof(double));
      }
    }
  }
  out.close();
  const bool wroteBin = static_cast<bool>(out);
  if (wroteBin && writeBrep && !WriteBrepSidecar(outputPath, bodies))
  {
    std::cerr << "f3d-step-tess: failed to write BREP sidecar for " << outputPath << "\n";
  }
  return wroteBin;
}
}

int main(int argc, char** argv)
{
  if (argc >= 3 && std::string(argv[1]) == "--batch")
  {
    const double linDefl = argc >= 4 ? std::atof(argv[3]) : 0.1;
    const double angDefl = argc >= 5 ? std::atof(argv[4]) : 0.5;
    const bool writeBrep = argc >= 6 && std::string(argv[5]) == "--brep";
    std::ifstream manifest(argv[2]);
    if (!manifest)
    {
      std::cerr << "f3d-step-tess: cannot open manifest " << argv[2] << "\n";
      return 2;
    }
    std::string line;
    int failures = 0;
    while (std::getline(manifest, line))
    {
      if (line.empty())
      {
        continue;
      }
      const auto tab = line.find('\t');
      if (tab == std::string::npos)
      {
        continue;
      }
      const std::string inPath = line.substr(0, tab);
      const std::string outPath = line.substr(tab + 1);
      if (!TessellateStep(inPath, outPath, linDefl, angDefl, writeBrep))
      {
        ++failures;
      }
    }
    return failures == 0 ? 0 : 1;
  }

  if (argc < 3)
  {
    std::cerr << "Usage: f3d-step-tess <input.step> <output.bin> [lin_defl] [ang_defl]\n"
              << "       f3d-step-tess --batch <manifest.tsv> [lin_defl] [ang_defl]\n";
    return 2;
  }

  const double linDefl = argc >= 4 ? std::atof(argv[3]) : 0.1;
  const double angDefl = argc >= 5 ? std::atof(argv[4]) : 0.5;
  return TessellateStep(argv[1], argv[2], linDefl, angDefl) ? 0 : 1;
}
