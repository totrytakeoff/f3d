#include "F3DMeasurementTools.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <queue>
#include <sstream>
#include <tuple>

namespace F3DMeasurementTools
{
Vec Add(const Vec& a, const Vec& b)
{
  return { a[0] + b[0], a[1] + b[1], a[2] + b[2] };
}
Vec Sub(const Vec& a, const Vec& b)
{
  return { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
}
Vec Mul(const Vec& a, double s)
{
  return { a[0] * s, a[1] * s, a[2] * s };
}
double Dot(const Vec& a, const Vec& b)
{
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec Cross(const Vec& a, const Vec& b)
{
  return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}
double Norm(const Vec& a)
{
  return std::sqrt(Dot(a, a));
}

Circle CircleThroughPoints(const Vec& a, const Vec& b, const Vec& c)
{
  const Vec u = Sub(b, a), v = Sub(c, a), n = Cross(u, v);
  const double n2 = Dot(n, n), scale = Dot(u, u) * Dot(v, v);
  if (scale <= 0 || n2 <= scale * 1e-14)
  {
    return {};
  }
  Circle result;
  result.Center =
    Add(a, Mul(Add(Mul(Cross(v, n), Dot(u, u)), Mul(Cross(n, u), Dot(v, v))), 0.5 / n2));
  result.Radius = Norm(Sub(result.Center, a));
  result.Normal = Mul(n, 1 / std::sqrt(n2));
  result.Valid = std::isfinite(result.Radius) && result.Radius > 0;
  return result;
}

Circle FitCircle(const std::vector<Vec>& points)
{
  if (points.size() < 8)
  {
    return {};
  }
  const Vec origin = points.front();
  const auto far = std::max_element(points.begin(), points.end(),
    [&](const Vec& a, const Vec& b) { return Norm(Sub(a, origin)) < Norm(Sub(b, origin)); });
  Vec u = Sub(*far, origin), n{};
  double best = 0;
  for (const Vec& p : points)
  {
    Vec trial = Cross(u, Sub(p, origin));
    if (Dot(trial, trial) > best)
    {
      n = trial;
      best = Dot(trial, trial);
    }
  }
  if (Norm(u) <= 0 || best <= std::pow(Norm(u), 4) * 1e-14)
  {
    return {};
  }
  u = Mul(u, 1 / Norm(u));
  n = Mul(n, 1 / Norm(n));
  const Vec v = Cross(n, u);
  double matrix[3][4]{};
  for (const Vec& p : points)
  {
    const Vec d = Sub(p, origin);
    const double x = Dot(d, u), y = Dot(d, v), r2 = x * x + y * y;
    const double row[3] = { 2 * x, 2 * y, 1 };
    for (int i = 0; i < 3; ++i)
    {
      for (int j = 0; j < 3; ++j)
      {
        matrix[i][j] += row[i] * row[j];
      }
      matrix[i][3] += row[i] * r2;
    }
  }
  for (int col = 0; col < 3; ++col)
  {
    int pivot = col;
    for (int r = col + 1; r < 3; ++r)
    {
      if (std::abs(matrix[r][col]) > std::abs(matrix[pivot][col]))
      {
        pivot = r;
      }
    }
    if (std::abs(matrix[pivot][col]) < 1e-18)
    {
      return {};
    }
    for (int j = col; j < 4; ++j)
    {
      std::swap(matrix[col][j], matrix[pivot][j]);
    }
    const double divisor = matrix[col][col];
    for (int j = col; j < 4; ++j)
    {
      matrix[col][j] /= divisor;
    }
    for (int r = 0; r < 3; ++r)
    {
      if (r != col)
      {
        const double factor = matrix[r][col];
        for (int j = col; j < 4; ++j)
        {
          matrix[r][j] -= factor * matrix[col][j];
        }
      }
    }
  }
  const double cx = matrix[0][3], cy = matrix[1][3], radius2 = cx * cx + cy * cy + matrix[2][3];
  if (radius2 <= 0)
  {
    return {};
  }
  Circle result;
  result.Center = Add(origin, Add(Mul(u, cx), Mul(v, cy)));
  result.Normal = n;
  result.Radius = std::sqrt(radius2);
  for (const Vec& p : points)
  {
    result.Residual = std::max({ result.Residual,
      std::abs(Norm(Sub(p, result.Center)) - result.Radius), std::abs(Dot(Sub(p, origin), n)) });
  }
  result.Valid = result.Residual <= std::max(1e-9, result.Radius * 0.001);
  return result;
}

const char* ModeName(Mode mode)
{
  switch (mode)
  {
    case Mode::Distance:
      return "两点距离";
    case Mode::Angle:
      return "三点夹角";
    case Mode::Circle:
      return "三点定圆";
    case Mode::Rim:
      return "圆边直径";
    case Mode::Planes:
      return "平面关系";
    case Mode::Gap:
      return "最小表面距离";
    case Mode::PointToPlane:
      return "点到面距离";
    case Mode::HoleCenterDistance:
      return "两孔中心距";
  }
  return "未知";
}
const char* UnitName(Unit unit)
{
  switch (unit)
  {
    case Unit::Millimeter:
      return "mm";
    case Unit::Centimeter:
      return "cm";
    case Unit::Meter:
      return "m";
    case Unit::Inch:
      return "in";
    default:
      return "模型单位";
  }
}
double MillimetersPerUnit(Unit unit)
{
  switch (unit)
  {
    case Unit::Millimeter:
      return 1;
    case Unit::Centimeter:
      return 10;
    case Unit::Meter:
      return 1000;
    case Unit::Inch:
      return 25.4;
    default:
      return 1;
  }
}
int RequiredPoints(Mode mode)
{
  return mode == Mode::Angle || mode == Mode::Circle ? 3 : mode == Mode::Rim ? 1 : 2;
}

void Session::SetMode(Mode mode)
{
  if (Tool != mode)
  {
    Save();
    Clear();
    Tool = mode;
  }
  Active = PanelVisible = true;
}
void Session::Save()
{
  if (Value.Valid)
  {
    if (History.size() == 20)
    {
      History.erase(History.begin());
    }
    History.push_back({ Tool, Points, Value });
  }
}
void Session::Clear()
{
  Points.clear();
  Value = {};
  ReplacePoint = -1;
}
void Session::NewMeasurement()
{
  Save();
  Clear();
  Active = PanelVisible = true;
}
void Session::Undo()
{
  if (!Points.empty())
  {
    Points.pop_back();
  }
  ReplacePoint = -1;
  Recompute();
}
void Session::Restore(std::size_t index)
{
  if (index >= History.size())
  {
    return;
  }
  const Snapshot snapshot = History[index];
  Tool = snapshot.Tool;
  Points = snapshot.Points;
  Value = snapshot.Value;
  ReplacePoint = -1;
}
void Session::AddPoint(const Sample& sample)
{
  PanelVisible = true;
  if (!std::all_of(sample.Position.begin(), sample.Position.end(),
        [](double x) { return std::isfinite(x); }) ||
    !std::all_of(
      sample.Normal.begin(), sample.Normal.end(), [](double x) { return std::isfinite(x); }))
  {
    Value.Message = "点坐标或法向无效";
    return;
  }
  if (ReplacePoint >= 0 && ReplacePoint < static_cast<int>(Points.size()))
  {
    Points[ReplacePoint] = sample;
    ReplacePoint = -1;
  }
  else
  {
    if (static_cast<int>(Points.size()) >= RequiredPoints(Tool))
    {
      NewMeasurement();
    }
    Points.push_back(sample);
  }
  Recompute();
}
void Session::Recompute()
{
  Value = {};
  if (static_cast<int>(Points.size()) < RequiredPoints(Tool))
  {
    return;
  }
  const Vec a = Points[0].Position;
  if (Tool == Mode::Rim || Tool == Mode::Gap)
  {
    return; // Geometry supplied by renderer.
  }
  const Vec b = Points[1].Position;
  Value.A = a;
  Value.B = b;
  if (Tool == Mode::Distance)
  {
    Value.Length = Norm(Sub(b, a));
    Value.HasLength = Value.Valid = true;
  }
  else if (Tool == Mode::Angle)
  {
    const Vec u = Sub(a, b), v = Sub(Points[2].Position, b);
    if (Norm(u) <= 0 || Norm(v) <= 0)
    {
      Value.Message = "两条射线长度必须大于零，P2 为角的顶点";
      return;
    }
    Value.Degrees =
      std::acos(std::clamp(Dot(u, v) / (Norm(u) * Norm(v)), -1.0, 1.0)) * 180 / std::acos(-1.0);
    Value.HasAngle = Value.Valid = true;
  }
  else if (Tool == Mode::Circle)
  {
    Value.Ring = CircleThroughPoints(a, b, Points[2].Position);
    Value.Valid = Value.Ring.Valid;
    Value.HasLength = Value.Valid;
    Value.Length = 2 * Value.Ring.Radius;
    if (!Value.Valid)
    {
      Value.Message = "请选取三个不同且不共线的点";
    }
  }
  else if (Tool == Mode::Planes)
  {
    Vec n = Points[0].Normal, m = Points[1].Normal;
    if (Norm(n) <= 0 || Norm(m) <= 0)
    {
      Value.Message = "请在两个表面上点选，以获取平面法向";
      return;
    }
    n = Mul(n, 1 / Norm(n));
    m = Mul(m, 1 / Norm(m));
    const double cosine = std::clamp(std::abs(Dot(n, m)), 0.0, 1.0);
    Value.Degrees = std::acos(cosine) * 180 / std::acos(-1.0);
    Value.HasAngle = Value.Valid = true;
    if (Norm(Cross(n, m)) <= 1e-6)
    {
      const double offset = Dot(Sub(b, a), n);
      Value.A = Sub(b, Mul(n, offset));
      Value.B = b;
      Value.Length = std::abs(offset);
      Value.HasLength = true;
    }
    else
    {
      Value.Message = "两平面不平行：显示夹角，不存在恒定间距";
    }
  }
  else if (Tool == Mode::PointToPlane)
  {
    Vec n = Points[1].Normal;
    if (Norm(n) <= 0)
    {
      Value.Message = "第 2 点请在表面上点选，以获取目标平面法向";
      return;
    }
    n = Mul(n, 1 / Norm(n));
    const double signedDist = Dot(Sub(a, b), n);
    Value.A = a;
    Value.B = Sub(a, Mul(n, signedDist));
    Value.Length = std::abs(signedDist);
    Value.HasLength = Value.Valid = true;
  }
  else if (Tool == Mode::HoleCenterDistance)
  {
    if (!Points[0].FittedRing.Valid || !Points[1].FittedRing.Valid)
    {
      Value.Message = "请依次单击两个闭合圆孔边";
      return;
    }
    Value.Ring = Points[0].FittedRing;
    Value.Ring2 = Points[1].FittedRing;
    Value.A = Value.Ring.Center;
    Value.B = Value.Ring2.Center;
    Value.Length = Norm(Sub(Value.B, Value.A));
    Value.HasLength = Value.Valid = true;
    if (Norm(Value.Ring.Normal) > 0 && Norm(Value.Ring2.Normal) > 0)
    {
      const Vec n1 = Mul(Value.Ring.Normal, 1 / Norm(Value.Ring.Normal));
      const Vec n2 = Mul(Value.Ring2.Normal, 1 / Norm(Value.Ring2.Normal));
      const double cosine = std::clamp(std::abs(Dot(n1, n2)), 0.0, 1.0);
      Value.Degrees = std::acos(cosine) * 180 / std::acos(-1.0);
      Value.HasAngle = true;
    }
  }
}
double Session::DisplayLength(double value) const
{
  return InputUnit == Unit::Unknown || OutputUnit == Unit::Unknown
    ? value
    : value * MillimetersPerUnit(InputUnit) / MillimetersPerUnit(OutputUnit);
}
const char* Session::LengthUnitName() const
{
  return UnitName(InputUnit == Unit::Unknown ? Unit::Unknown
      : OutputUnit == Unit::Unknown          ? InputUnit
                                             : OutputUnit);
}
const char* Session::GeometrySource() const
{
  if (Value.Valid && Tool == Mode::HoleCenterDistance && Value.Ring.Analytic != Value.Ring2.Analytic)
  {
    return "OCCT 解析圆边与网格拟合";
  }
  if (Tool == Mode::Gap)
  {
    return Value.Valid && Value.OCCTSurface ? "OCCT 曲面" : "显示网格";
  }
  if (Tool == Mode::Rim || Tool == Mode::HoleCenterDistance)
  {
    return Value.Valid && Value.Ring.Analytic ? "OCCT 解析圆边" : "显示网格";
  }
  bool analyticCenter = false, analyticFeature = false, mesh = false, specified = false;
  for (const Sample& p : Points)
  {
    if (p.Kind == "解析圆心")
    {
      analyticCenter = true;
    }
    else if (p.Kind == "解析端点" || p.Kind == "解析中点" || p.Kind == "解析直线" ||
      p.Kind == "解析圆弧")
    {
      analyticFeature = true;
    }
    else if (p.Kind == "指定坐标" || p.Kind == "指定坐标／法向")
    {
      specified = true;
    }
    else if (p.Kind == "表面" || p.Kind == "网格顶点")
    {
      mesh = true;
    }
  }
  const bool analytic = analyticCenter || analyticFeature;
  if (!analytic && !mesh && !specified)
  {
    return "显示网格";
  }
  if (analyticFeature)
  {
    if (mesh)
    {
      return specified ? "OCCT 解析几何、显示网格与指定坐标" : "OCCT 解析几何与显示网格";
    }
    return specified ? "OCCT 解析几何与指定坐标" : "OCCT 解析几何";
  }
  if (analytic && !mesh && !specified)
  {
    return "OCCT 解析圆心";
  }
  if (analytic && mesh)
  {
    return specified ? "OCCT 解析圆心、显示网格与指定坐标" : "OCCT 解析圆心与显示网格";
  }
  if (analytic)
  {
    return "OCCT 解析圆心与指定坐标";
  }
  if (mesh && specified)
  {
    return "显示网格与指定坐标";
  }
  return specified ? "指定坐标" : "显示网格";
}

std::string Session::Report() const
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(Decimals) << ModeName(Tool) << '\n';
  if (Value.Valid)
  {
    if (Value.HasLength)
    {
      const char* lenLabel = (Tool == Mode::Circle || Tool == Mode::Rim) ? "直径："
        : (Tool == Mode::HoleCenterDistance)                             ? "中心距："
        : (Tool == Mode::PointToPlane)                                   ? "垂直距离："
                                                                         : "距离：";
      out << lenLabel << DisplayLength(Value.Length) << ' ' << LengthUnitName() << '\n';
    }
    if (Value.HasAngle)
    {
      out << (Tool == Mode::HoleCenterDistance ? "轴线夹角：" : "夹角：") << Value.Degrees
          << " °\n";
    }
    if (Value.Ring.Valid && Tool != Mode::HoleCenterDistance)
    {
      out << "半径：" << DisplayLength(Value.Ring.Radius) << ' ' << LengthUnitName() << '\n';
      out << "圆心：" << DisplayLength(Value.Ring.Center[0]) << ", "
          << DisplayLength(Value.Ring.Center[1]) << ", " << DisplayLength(Value.Ring.Center[2])
          << ' ' << LengthUnitName() << '\n';
    }
    if (Tool == Mode::HoleCenterDistance && Value.Ring.Valid && Value.Ring2.Valid)
    {
      out << "孔 1 直径：" << DisplayLength(2 * Value.Ring.Radius) << "  孔 2 直径："
          << DisplayLength(2 * Value.Ring2.Radius) << ' ' << LengthUnitName() << '\n';
    }
    if (Tool == Mode::Distance || Tool == Mode::Gap || Tool == Mode::Planes ||
      Tool == Mode::PointToPlane || Tool == Mode::HoleCenterDistance)
    {
      const Vec d = Sub(Value.B, Value.A);
      out << "dX: " << DisplayLength(d[0]) << "  dY: " << DisplayLength(d[1])
          << "  dZ: " << DisplayLength(d[2]) << ' ' << LengthUnitName() << '\n';
    }
    if (Tool == Mode::Gap || (Tool == Mode::Planes && Value.HasLength) ||
      Tool == Mode::PointToPlane)
    {
      out << (Tool == Mode::PointToPlane ? "测量点：" : "结果点 A：") << DisplayLength(Value.A[0])
          << ", " << DisplayLength(Value.A[1]) << ", " << DisplayLength(Value.A[2]) << ' '
          << LengthUnitName() << '\n';
      out << (Tool == Mode::PointToPlane ? "平面垂足：" : "结果点 B：") << DisplayLength(Value.B[0])
          << ", " << DisplayLength(Value.B[1]) << ", " << DisplayLength(Value.B[2]) << ' '
          << LengthUnitName() << '\n';
    }
  }
  for (std::size_t i = 0; i < Points.size(); ++i)
  {
    const auto& p = Points[i];
    out << "P" << i + 1 << ": " << DisplayLength(p.Position[0]) << ", "
        << DisplayLength(p.Position[1]) << ", " << DisplayLength(p.Position[2]) << " [" << p.Kind
        << "] " << p.Object << '\n';
  }
  if (!Value.Message.empty())
  {
    out << Value.Message << '\n';
  }
  out << "几何来源：" << GeometrySource() << "；世界坐标；输入单位：" << UnitName(InputUnit) << '\n';
  return out.str();
}

namespace
{
Vec ClosestSegment(const Vec& p, const Vec& a, const Vec& b)
{
  const Vec ab = Sub(b, a);
  const double length = Dot(ab, ab);
  return Add(a, Mul(ab, length > 0 ? std::clamp(Dot(Sub(p, a), ab) / length, 0.0, 1.0) : 0));
}
Vec ClosestTriangle(const Vec& p, const Triangle& t)
{
  const Vec a = t[0], b = t[1], c = t[2], ab = Sub(b, a), ac = Sub(c, a), ap = Sub(p, a);
  if (Dot(Cross(ab, ac), Cross(ab, ac)) <= Dot(ab, ab) * Dot(ac, ac) * 1e-28)
  {
    Vec result = ClosestSegment(p, a, b);
    for (const Vec q : { ClosestSegment(p, a, c), ClosestSegment(p, b, c) })
    {
      if (Dot(Sub(q, p), Sub(q, p)) < Dot(Sub(result, p), Sub(result, p)))
      {
        result = q;
      }
    }
    return result;
  }
  const double d1 = Dot(ab, ap), d2 = Dot(ac, ap);
  if (d1 <= 0 && d2 <= 0)
  {
    return a;
  }
  const Vec bp = Sub(p, b);
  const double d3 = Dot(ab, bp), d4 = Dot(ac, bp);
  if (d3 >= 0 && d4 <= d3)
  {
    return b;
  }
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0)
  {
    return Add(a, Mul(ab, d1 / (d1 - d3)));
  }
  const Vec cp = Sub(p, c);
  const double d5 = Dot(ab, cp), d6 = Dot(ac, cp);
  if (d6 >= 0 && d5 <= d6)
  {
    return c;
  }
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0)
  {
    return Add(a, Mul(ac, d2 / (d2 - d6)));
  }
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0)
  {
    return Add(b, Mul(Sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
  }
  return Add(a, Add(Mul(ab, vb / (va + vb + vc)), Mul(ac, vc / (va + vb + vc))));
}
std::pair<Vec, Vec> SegmentPair(const Vec& p, const Vec& q, const Vec& r, const Vec& s)
{
  const Vec d1 = Sub(q, p), d2 = Sub(s, r), offset = Sub(p, r);
  const double a = Dot(d1, d1), e = Dot(d2, d2), f = Dot(d2, offset);
  double t = 0, u = 0;
  if (a <= 0 && e <= 0)
  {
    return { p, r };
  }
  if (a <= 0)
  {
    u = std::clamp(f / e, 0.0, 1.0);
  }
  else
  {
    const double c = Dot(d1, offset);
    if (e <= 0)
    {
      t = std::clamp(-c / a, 0.0, 1.0);
    }
    else
    {
      const double b = Dot(d1, d2), denom = a * e - b * b;
      if (denom > a * e * 1e-15)
      {
        t = std::clamp((b * f - c * e) / denom, 0.0, 1.0);
      }
      u = (b * t + f) / e;
      if (u < 0)
      {
        u = 0;
        t = std::clamp(-c / a, 0.0, 1.0);
      }
      else if (u > 1)
      {
        u = 1;
        t = std::clamp((b - c) / a, 0.0, 1.0);
      }
    }
  }
  return { Add(p, Mul(d1, t)), Add(r, Mul(d2, u)) };
}
bool SegmentTriangle(const Vec& p, const Vec& q, const Triangle& t, Vec& hit)
{
  const Vec edge1 = Sub(t[1], t[0]), edge2 = Sub(t[2], t[0]), direction = Sub(q, p);
  const Vec h = Cross(direction, edge2);
  const double determinant = Dot(edge1, h);
  const double scale = Norm(edge1) * Norm(edge2) * Norm(direction);
  if (scale <= 0 || std::abs(determinant) <= scale * 1e-14)
  {
    return false;
  }
  const Vec s = Sub(p, t[0]);
  const double u = Dot(s, h) / determinant;
  if (u < 0 || u > 1)
  {
    return false;
  }
  const Vec cross = Cross(s, edge1);
  const double v = Dot(direction, cross) / determinant;
  if (v < 0 || u + v > 1)
  {
    return false;
  }
  const double along = Dot(edge2, cross) / determinant;
  if (along < 0 || along > 1)
  {
    return false;
  }
  hit = Add(p, Mul(direction, along));
  return true;
}
Mesh::Closest TrianglePair(const Triangle& a, const Triangle& b)
{
  Mesh::Closest best;
  double best2 = std::numeric_limits<double>::infinity();
  auto update = [&](const Vec& p, const Vec& q)
  {
    const double d2 = Dot(Sub(p, q), Sub(p, q));
    if (d2 < best2)
    {
      best2 = d2;
      best = { true, std::sqrt(d2), p, q };
    }
  };
  for (int i = 0; i < 3; ++i)
  {
    Vec hit;
    if (SegmentTriangle(a[i], a[(i + 1) % 3], b, hit) ||
      SegmentTriangle(b[i], b[(i + 1) % 3], a, hit))
    {
      return { true, 0, hit, hit };
    }
    update(a[i], ClosestTriangle(a[i], b));
    update(ClosestTriangle(b[i], a), b[i]);
    for (int j = 0; j < 3; ++j)
    {
      const auto [p, q] = SegmentPair(a[i], a[(i + 1) % 3], b[j], b[(j + 1) % 3]);
      update(p, q);
    }
  }
  return best;
}
}

Mesh::Mesh(std::vector<Triangle> triangles)
  : Triangles(std::move(triangles))
{
  Triangles.erase(std::remove_if(Triangles.begin(), Triangles.end(),
                    [](const Triangle& t)
                    {
                      for (const Vec& p : t)
                      {
                        for (double x : p)
                        {
                          if (!std::isfinite(x))
                          {
                            return true;
                          }
                        }
                      }
                      return false;
                    }),
    Triangles.end());
  if (!Triangles.empty())
  {
    Build(0, Triangles.size());
  }
}
int Mesh::Build(std::size_t begin, std::size_t end)
{
  Node node;
  node.Min.fill(std::numeric_limits<double>::infinity());
  node.Max.fill(-std::numeric_limits<double>::infinity());
  node.Begin = begin;
  node.End = end;
  for (std::size_t i = begin; i < end; ++i)
  {
    for (const Vec& p : Triangles[i])
    {
      for (int axis = 0; axis < 3; ++axis)
      {
        node.Min[axis] = std::min(node.Min[axis], p[axis]);
        node.Max[axis] = std::max(node.Max[axis], p[axis]);
      }
    }
  }
  const int id = static_cast<int>(Nodes.size());
  Nodes.push_back(node);
  if (end - begin > 8)
  {
    int axis = 0;
    for (int a = 1; a < 3; ++a)
    {
      if (node.Max[a] - node.Min[a] > node.Max[axis] - node.Min[axis])
      {
        axis = a;
      }
    }
    const std::size_t mid = begin + (end - begin) / 2;
    std::nth_element(Triangles.begin() + begin, Triangles.begin() + mid, Triangles.begin() + end,
      [axis](const Triangle& a, const Triangle& b)
      { return a[0][axis] + a[1][axis] + a[2][axis] < b[0][axis] + b[1][axis] + b[2][axis]; });
    const int left = Build(begin, mid), right = Build(mid, end);
    Nodes[id].Left = left;
    Nodes[id].Right = right;
  }
  return id;
}
Mesh::Closest Mesh::DistanceTo(const Mesh& other) const
{
  Closest best;
  if (Nodes.empty() || other.Nodes.empty())
  {
    return best;
  }
  double best2 = std::numeric_limits<double>::infinity();
  auto lower = [&](int a, int b)
  {
    double sum = 0;
    for (int k = 0; k < 3; ++k)
    {
      const double gap = std::max(
        { 0.0, Nodes[a].Min[k] - other.Nodes[b].Max[k], other.Nodes[b].Min[k] - Nodes[a].Max[k] });
      sum += gap * gap;
    }
    return sum;
  };
  using Pair = std::tuple<double, int, int>;
  std::priority_queue<Pair, std::vector<Pair>, std::greater<Pair>> queue;
  queue.emplace(lower(0, 0), 0, 0);
  while (!queue.empty())
  {
    const auto [bound, a, b] = queue.top();
    queue.pop();
    if (bound >= best2)
    {
      continue;
    }
    const Node& n = Nodes[a];
    const Node& m = other.Nodes[b];
    if (n.Left < 0 && m.Left < 0)
    {
      for (std::size_t i = n.Begin; i < n.End; ++i)
      {
        for (std::size_t j = m.Begin; j < m.End; ++j)
        {
          const auto candidate = TrianglePair(Triangles[i], other.Triangles[j]);
          if (candidate.Valid && candidate.Distance * candidate.Distance < best2)
          {
            best = candidate;
            best2 = best.Distance * best.Distance;
            if (best2 == 0)
            {
              return best;
            }
          }
        }
      }
    }
    else if (m.Left < 0 || (n.Left >= 0 && n.End - n.Begin >= m.End - m.Begin))
    {
      queue.emplace(lower(n.Left, b), n.Left, b);
      queue.emplace(lower(n.Right, b), n.Right, b);
    }
    else
    {
      queue.emplace(lower(a, m.Left), a, m.Left);
      queue.emplace(lower(a, m.Right), a, m.Right);
    }
  }
  return best;
}
}
