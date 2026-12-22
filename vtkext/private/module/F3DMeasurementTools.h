#ifndef F3DMeasurementTools_h
#define F3DMeasurementTools_h

#include <array>
#include <string>
#include <vector>

namespace F3DMeasurementTools
{
using Vec = std::array<double, 3>;
using Triangle = std::array<Vec, 3>;

enum class Mode
{
  Distance,
  Angle,
  Circle,
  Rim,
  Planes,
  Gap,
  PointToPlane,
  HoleCenterDistance
};
enum class Unit
{
  Unknown,
  Millimeter,
  Centimeter,
  Meter,
  Inch
};

struct Circle
{
  Vec Center{};
  Vec Normal{};
  double Radius = 0;
  double Residual = 0;
  bool Valid = false;
  bool Analytic = false;
};

struct Sample
{
  Vec Position{};
  Vec Normal{};
  std::string Object;
  std::string Kind = "表面";
  Circle FittedRing;
};

struct Result
{
  bool Valid = false;
  bool HasLength = false;
  bool HasAngle = false;
  double Length = 0;
  double Degrees = 0;
  Circle Ring;
  Circle Ring2;
  Vec A{};
  Vec B{};
  bool OCCTSurface = false;
  std::string Message;
};

struct Snapshot
{
  Mode Tool;
  std::vector<Sample> Points;
  Result Value;
};

// Pure geometry/state routines: results use input scene coordinates throughout.
Vec Add(const Vec& a, const Vec& b);
Vec Sub(const Vec& a, const Vec& b);
Vec Mul(const Vec& a, double scale);
double Dot(const Vec& a, const Vec& b);
Vec Cross(const Vec& a, const Vec& b);
double Norm(const Vec& a);
Circle CircleThroughPoints(const Vec& a, const Vec& b, const Vec& c);
Circle FitCircle(const std::vector<Vec>& points);
const char* ModeName(Mode mode);
const char* UnitName(Unit unit);
double MillimetersPerUnit(Unit unit);
int RequiredPoints(Mode mode);

struct Session
{
  Mode Tool = Mode::Distance;
  bool Active = false;
  bool PanelVisible = false;
  bool SnapVertices = true;
  bool SnapCenter = false;
  bool SnapFeature = false;
  int ReplacePoint = -1;
  int Decimals = 3;
  Unit InputUnit = Unit::Unknown;
  Unit OutputUnit = Unit::Unknown;
  std::vector<Sample> Points;
  std::vector<Snapshot> History;
  Result Value;

  void SetMode(Mode mode);
  void AddPoint(const Sample& sample);
  void Recompute();
  void NewMeasurement();
  void Clear();
  void Undo();
  void Save();
  void Restore(std::size_t index);
  double DisplayLength(double value) const;
  const char* LengthUnitName() const;
  const char* GeometrySource() const;
  std::string Report() const;
};

// AABB hierarchy with triangle/triangle distances, including edge/edge and
// surface intersections. It is a distance between mesh SURFACES, not a test
// for solid containment or penetration depth.
class Mesh
{
public:
  explicit Mesh(std::vector<Triangle> triangles);
  struct Closest
  {
    bool Valid = false;
    double Distance = 0;
    Vec A{};
    Vec B{};
  };
  Closest DistanceTo(const Mesh& other) const;

private:
  struct Node
  {
    Vec Min{};
    Vec Max{};
    std::size_t Begin = 0;
    std::size_t End = 0;
    int Left = -1;
    int Right = -1;
  };
  std::vector<Triangle> Triangles;
  std::vector<Node> Nodes;
  int Build(std::size_t begin, std::size_t end);
};
}
#endif
