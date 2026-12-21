#include <BRepAdaptor_Curve.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Circ.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
      if (!std::isfinite(first) || !std::isfinite(last) ||
        std::abs(last - first - twoPi) > 1e-9)
      {
        continue;
      }
      const gp_Circ circle = curve.Circle();
      const double radius = circle.Radius();
      if (!std::isfinite(radius) || radius <= 0.0)
      {
        continue;
      }
      const gp_Pnt c = circle.Location();
      const gp_Pnt u = c.Translated(gp_Vec(circle.XAxis().Direction()) * radius);
      const gp_Pnt v = c.Translated(gp_Vec(circle.YAxis().Direction()) * radius);
      const std::array<double, 9> row = { c.X(), c.Y(), c.Z(), u.X(), u.Y(), u.Z(), v.X(),
        v.Y(), v.Z() };
      bool finite = true;
      for (const double value : row)
      {
        if (!std::isfinite(value))
        {
          finite = false;
          break;
        }
      }
      if (finite)
      {
        out.Circles.push_back(row);
      }
    }
    catch (const Standard_Failure&)
    {
      // Some imported edges only expose a p-curve. Mesh fallback, no circle metadata.
    }
  }
}

bool TessellateStep(
  const std::string& inputPath, const std::string& outputPath, double linDefl, double angDefl)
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
  return static_cast<bool>(out);
}
}

int main(int argc, char** argv)
{
  if (argc >= 3 && std::string(argv[1]) == "--batch")
  {
    const double linDefl = argc >= 4 ? std::atof(argv[3]) : 0.1;
    const double angDefl = argc >= 5 ? std::atof(argv[4]) : 0.5;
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
      if (!TessellateStep(inPath, outPath, linDefl, angDefl))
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
