#include "F3DMeasurementTools.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>

using namespace F3DMeasurementTools;
namespace
{
int failures = 0;
void Check(bool condition, const char* name)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << name << '\n';
    ++failures;
  }
}
void Near(double a, double b, const char* name)
{
  Check(std::isfinite(a) && std::abs(a - b) <= 1e-8 * std::max({ 1.0, std::abs(a), std::abs(b) }),
    name);
}
Sample Point(double x, double y, double z)
{
  return { { x, y, z }, {}, "fixture", "Coordinates", {} };
}
}
int main()
{
  Session state;
  state.SetMode(Mode::Distance);
  state.AddPoint(Point(0, 0, 0));
  state.AddPoint(Point(3, 4, 0));
  Near(state.Value.Length, 5, "3-4-5 distance");
  state.Active = false;
  Check(state.Points.size() == 2, "pause retains points");
  state.InputUnit = Unit::Millimeter;
  state.OutputUnit = Unit::Inch;
  Near(state.DisplayLength(25.4), 1, "mm to inches");
  state.InputUnit = Unit::Unknown;
  Near(state.DisplayLength(25.4), 25.4, "unknown unit not converted");
  state.ReplacePoint = 1;
  state.AddPoint(Point(0, 0, 12));
  Near(state.Value.Length, 12, "replace endpoint");
  state.NewMeasurement();
  Check(state.History.size() == 1 && state.Points.empty(), "new measurement archives result");
  state.Restore(0);
  Near(state.Value.Length, 12, "restore result");
  state.Undo();
  Check(!state.Value.Valid && state.Points.size() == 1, "undo endpoint");
  state.SetMode(Mode::Angle);
  state.AddPoint(Point(1, 0, 0));
  state.AddPoint(Point(0, 0, 0));
  state.AddPoint(Point(0, 1, 0));
  Near(state.Value.Degrees, 90, "right angle with P2 vertex");
  state.Clear();
  state.AddPoint(Point(0, 0, 0));
  state.AddPoint(Point(0, 0, 0));
  state.AddPoint(Point(1, 0, 0));
  Check(!state.Value.Valid, "zero length angle rejected");
  state.SetMode(Mode::Circle);
  state.AddPoint(Point(1, 0, 0));
  state.AddPoint(Point(0, 1, 0));
  state.AddPoint(Point(-1, 0, 0));
  Near(state.Value.Length, 2, "circle diameter");
  Near(Norm(state.Value.Ring.Center), 0, "circle center");
  Check(
    !CircleThroughPoints({ 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 }).Valid, "collinear circle rejected");
  std::vector<Vec> ring;
  for (int i = 0; i < 64; ++i)
  {
    const double a = 2 * std::acos(-1.0) * i / 64;
    ring.push_back({ 100 + 5 * std::cos(a), -30, 20 + 5 * std::sin(a) });
  }
  Circle fit = FitCircle(ring);
  Check(fit.Valid, "circle rim fit valid");
  Near(fit.Radius, 5, "rim radius");
  Near(Norm(Sub(fit.Center, { 100, -30, 20 })), 0, "rim center in rotated plane");
  ring[3][1] += 1;
  Check(!FitCircle(ring).Valid, "nonplanar loop rejected");
  for (int i = 0; i < 64; ++i)
  {
    const double a = 2 * std::acos(-1.0) * i / 64;
    ring[i] = { 2 * std::cos(a), std::sin(a), 0 };
  }
  Check(!FitCircle(ring).Valid, "ellipse rejected as circle");
  state.SetMode(Mode::Planes);
  state.AddPoint({ { 0, 0, 0 }, { 0, 0, 1 }, "Plane A", "表面", {} });
  state.AddPoint({ { 100, 100, 7 }, { 0, 0, -1 }, "Plane B", "表面", {} });
  Near(state.Value.Length, 7, "plane offset ignores tangential spacing");
  Near(state.Value.Degrees, 0, "antiparallel normals same plane direction");
  state.ReplacePoint = 1;
  state.AddPoint({ { 0, 0, 0 }, { 1, 0, 0 }, "Plane C", "表面", {} });
  Check(state.Value.HasAngle && !state.Value.HasLength, "nonparallel planes have no constant gap");
  Near(state.Value.Degrees, 90, "plane angle");
  const Triangle a = { Vec{ -2, -2, 0 }, Vec{ 2, -2, 0 }, Vec{ 0, 2, 0 } };
  const Triangle parallel = { Vec{ -1, -1, 7 }, Vec{ 1, -1, 7 }, Vec{ 0, 1, 7 } };
  auto gap = Mesh({ a }).DistanceTo(Mesh({ parallel }));
  Near(gap.Distance, 7, "parallel surfaces");
  const Triangle crossing = { Vec{ 0, 0, -2 }, Vec{ 0, 0, 2 }, Vec{ 1, 0, 2 } };
  Near(Mesh({ a }).DistanceTo(Mesh({ crossing })).Distance, 0, "edge through triangle interior");
  const Triangle lineA = { Vec{ -2, 0, 0 }, Vec{ 2, 0, 0 }, Vec{ 0, 0, 0 } };
  const Triangle lineB = { Vec{ 0, -2, 3 }, Vec{ 0, 2, 3 }, Vec{ 0, 0, 3 } };
  Near(Mesh({ lineA }).DistanceTo(Mesh({ lineB })).Distance, 3,
    "edge-edge interior minimum and degenerate triangles");
  Check(!Mesh({}).DistanceTo(Mesh({ a })).Valid, "empty surface rejected");
  // Check hierarchy pruning independently of the candidate-triangle kernel.
  std::mt19937 random(12345);
  std::uniform_real_distribution<double> sample(-4, 4);
  std::vector<Triangle> as, bs;
  for (int i = 0; i < 35; ++i)
  {
    Triangle ta, tb;
    for (int p = 0; p < 3; ++p)
    {
      ta[p] = { sample(random), sample(random), sample(random) };
      tb[p] = { sample(random) + 12, sample(random), sample(random) };
    }
    as.push_back(ta);
    bs.push_back(tb);
  }
  double brute = std::numeric_limits<double>::infinity();
  for (const auto& ta : as)
  {
    for (const auto& tb : bs)
    {
      brute = std::min(brute, Mesh({ ta }).DistanceTo(Mesh({ tb })).Distance);
    }
  }
  auto accelerated = Mesh(as).DistanceTo(Mesh(bs));
  Near(accelerated.Distance, brute, "BVH result equals exhaustive triangle search");
  auto reverse = Mesh(bs).DistanceTo(Mesh(as));
  Near(reverse.Distance, brute, "surface distance symmetric");
  Near(Norm(Sub(accelerated.A, accelerated.B)), brute, "reported nearest endpoints match distance");
  {
    Session snap;
    Check(!snap.SnapCenter, "analytic center snap defaults off");
    snap.SetMode(Mode::Distance);
    const Circle ring{ { 0, 0, 4 }, { 0, 0, 1 }, 5, 0, true, true };
    const Circle ring2{ { 24, 0, 4 }, { 0, 0, 1 }, 5, 0, true, true };
    snap.AddPoint({ ring.Center, ring.Normal, "Hole A", "解析圆心", ring });
    snap.AddPoint({ ring2.Center, ring2.Normal, "Hole B", "解析圆心", ring2 });
    Near(snap.Value.Length, 24, "snap centers distance");
    Check(std::string(snap.GeometrySource()) == "OCCT 解析圆心", "all analytic centers source");
    Check(snap.Report().find("[解析圆心]") != std::string::npos, "report marks analytic center");
    snap.ReplacePoint = 1;
    snap.AddPoint({ { 12, 0, 4 }, { 0, 0, 1 }, "Face", "表面", {} });
    Check(std::string(snap.GeometrySource()) == "OCCT 解析圆心与显示网格",
      "mixed analytic center and mesh source");
    Session script;
    script.SetMode(Mode::Distance);
    script.AddPoint(Point(0, 0, 0));
    script.AddPoint(Point(3, 4, 0));
    Check(std::string(script.GeometrySource()) != "OCCT 解析圆心",
      "specified coordinates are not analytic");
    Session scriptExplicit;
    scriptExplicit.SetMode(Mode::Distance);
    scriptExplicit.AddPoint({ { 0, 0, 0 }, {}, "脚本", "指定坐标", {} });
    scriptExplicit.AddPoint({ { 3, 4, 0 }, {}, "脚本", "指定坐标", {} });
    Check(
      std::string(scriptExplicit.GeometrySource()) == "指定坐标", "specified coordinate source");
  }
  {
    Session surface;
    surface.SetMode(Mode::Gap);
    surface.Value.Valid = surface.Value.HasLength = true;
    surface.Value.Length = 5;
    surface.Value.OCCTSurface = true;
    Check(std::string(surface.GeometrySource()) == "OCCT 曲面", "OCCT surface source label");
    surface.NewMeasurement();
    Check(!surface.Value.Valid && !surface.Value.OCCTSurface, "new measurement clears source");
    surface.Restore(0);
    Check(surface.Value.OCCTSurface && surface.Value.Length == 5, "restore keeps surface source");
    Check(std::string(surface.GeometrySource()) == "OCCT 曲面", "restored surface source label");
  }
  if (failures)
  {
    return EXIT_FAILURE;
  }
  std::cout << "Measurement geometry, state, units and BVH regressions passed.\n";
  return EXIT_SUCCESS;
}
