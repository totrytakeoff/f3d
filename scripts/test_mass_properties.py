#!/usr/bin/env python3
"""Viewer script regressions for on-demand mass properties of display meshes and STEP solids.

Uses embedded glTF boxes and the repository STEP fixture, no private fixtures.
"""

import argparse
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Unit cube vertices in local coordinates.
BOX_VERTICES = [
    (0.0, 0.0, 0.0),
    (1.0, 0.0, 0.0),
    (1.0, 1.0, 0.0),
    (0.0, 1.0, 0.0),
    (0.0, 0.0, 1.0),
    (1.0, 0.0, 1.0),
    (1.0, 1.0, 1.0),
    (0.0, 1.0, 1.0),
]

# Outward-oriented triangles. The last two triangles form the +X face.
BOX_TRIANGLES = [
    (0, 2, 1), (0, 3, 2),
    (4, 5, 6), (4, 6, 7),
    (0, 1, 5), (0, 5, 4),
    (3, 7, 6), (3, 6, 2),
    (0, 4, 7), (0, 7, 3),
    (1, 2, 6), (1, 6, 5),
]


def box_matrix(tx, ty, tz, sx, sy, sz, angle_deg=0.0):
    """Column-major glTF matrix: translate * rotate_z * scale."""
    angle = math.radians(angle_deg)
    c, s = math.cos(angle), math.sin(angle)
    return [
        c * sx, s * sx, 0.0, 0.0,
        -s * sy, c * sy, 0.0, 0.0,
        0.0, 0.0, sz, 0.0,
        tx, ty, tz, 1.0,
    ]


def write_box_gltf(directory, name, matrix, open_box=False,
                   generator="mass-properties-test"):
    triangles = BOX_TRIANGLES[:-2] if open_box else BOX_TRIANGLES
    positions = b"".join(struct.pack("<3f", *vertex) for vertex in BOX_VERTICES)
    indices = b"".join(struct.pack("<H", index) for tri in triangles for index in tri)
    padding = (-len(indices)) % 4
    blob = positions + indices + b"\x00" * padding
    index_offset = len(positions)
    gltf = {
        "asset": {"version": "2.0", "generator": generator},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Box", "mesh": 0, "matrix": [float(v) for v in matrix]}],
        "meshes": [{
            "name": "BoxMesh",
            "primitives": [{
                "attributes": {"POSITION": 0},
                "indices": 1,
                "mode": 4,
            }],
        }],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": 5126,
                "count": len(BOX_VERTICES),
                "type": "VEC3",
                "min": [0.0, 0.0, 0.0],
                "max": [1.0, 1.0, 1.0],
            },
            {
                "bufferView": 1,
                "componentType": 5123,
                "count": len(triangles) * 3,
                "type": "SCALAR",
            },
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "target": 34962},
            {
                "buffer": 0,
                "byteOffset": index_offset,
                "byteLength": len(indices),
                "target": 34963,
            },
        ],
        "buffers": [{"uri": name + ".bin", "byteLength": len(blob)}],
    }
    bin_path = directory / (name + ".bin")
    bin_path.write_bytes(blob)
    gltf_path = directory / (name + ".gltf")
    gltf_path.write_text(json.dumps(gltf), encoding="utf-8")
    return gltf_path, bin_path


def expected_properties(density, length_scale=1.0):
    """Analytic box: unit cube scaled 2x3x4, rotated 45 deg around Z, then translated."""
    sx, sy, sz = 2.0, 3.0, 4.0
    tx, ty, tz = 10.0, 20.0, 30.0
    unit = length_scale
    angle = math.radians(45.0)
    c, s = math.cos(angle), math.sin(angle)
    volume = sx * sy * sz * unit ** 3
    area = 2.0 * (sx * sy + sx * sz + sy * sz) * unit ** 2
    centroid = [
        (c * sx * 0.5 - s * sy * 0.5 + tx) * unit,
        (s * sx * 0.5 + c * sy * 0.5 + ty) * unit,
        (sz * 0.5 + tz) * unit,
    ]
    result = {
        "volume_mm3": volume,
        "surface_area_mm2": area,
        "centroid_mm": centroid,
    }
    if density is not None:
        mass = density * volume * 1e-9
        length = unit ** 2
        a = mass * (sy ** 2 + sz ** 2) / 12.0 * length
        b = mass * (sx ** 2 + sz ** 2) / 12.0 * length
        cc = mass * (sx ** 2 + sy ** 2) / 12.0 * length
        result.update({
            "density_kg_m3": density,
            "mass_kg": mass,
            "inertia_kg_mm2": {
                "ixx": c * c * a + s * s * b,
                "iyy": s * s * a + c * c * b,
                "izz": cc,
                "ixy": c * s * (a - b),
                "ixz": 0.0,
                "iyz": 0.0,
            },
        })
    else:
        result.update({
            "density_kg_m3": None,
            "mass_kg": None,
            "inertia_kg_mm2": None,
        })
    return result


def check_close(actual, expected, label):
    if isinstance(actual, bool) or not isinstance(actual, (int, float)):
        raise AssertionError(f"{label}: expected number, got {actual!r}")
    if not math.isfinite(actual):
        raise AssertionError(f"{label}: non-finite value {actual!r}")
    if not math.isclose(actual, expected, rel_tol=1e-6, abs_tol=1e-12):
        raise AssertionError(f"{label}: {actual!r} != {expected!r}")


def check_properties(actual, expected, label):
    assert actual["geometry_source"] == "display_mesh", actual
    for key in ("volume_mm3", "surface_area_mm2"):
        check_close(actual[key], expected[key], f"{label}.{key}")
    for index, value in enumerate(expected["centroid_mm"]):
        check_close(actual["centroid_mm"][index], value, f"{label}.centroid_mm[{index}]")
    if expected["density_kg_m3"] is None:
        for key in ("density_kg_m3", "mass_kg", "inertia_kg_mm2"):
            if actual[key] is not None:
                raise AssertionError(f"{label}.{key}: expected null, got {actual[key]!r}")
        return
    check_close(actual["density_kg_m3"], expected["density_kg_m3"], f"{label}.density_kg_m3")
    check_close(actual["mass_kg"], expected["mass_kg"], f"{label}.mass_kg")
    inertia = actual["inertia_kg_mm2"]
    if not isinstance(inertia, dict):
        raise AssertionError(f"{label}.inertia_kg_mm2: expected object, got {inertia!r}")
    for key, value in expected["inertia_kg_mm2"].items():
        check_close(inertia[key], value, f"{label}.inertia_kg_mm2.{key}")


def camera_args(center):
    distance = 24.0
    return [
        "--resolution=800,800",
        "--camera-position={:.6f},{:.6f},{:.6f}".format(
            center[0], center[1], center[2] + distance),
        "--camera-focal-point={:.6f},{:.6f},{:.6f}".format(*center),
        "--camera-view-up=0,1,0",
        "--camera-view-angle=30",
        "--camera-orthographic=false",
    ]


def extract_json_lines(text):
    objects = []
    for line in text.splitlines():
        stripped = line.strip()
        if not (stripped.startswith("{") and stripped.endswith("}")):
            continue
        try:
            parsed = json.loads(stripped)
        except json.JSONDecodeError:
            continue
        if isinstance(parsed, dict):
            objects.append(parsed)
    return objects


def run_viewer(viewer, model, temp_root, commands, name, camera, expect_success=True):
    script = temp_root / (name + ".txt")
    script.write_text("\n".join(commands) + "\n", encoding="utf-8")
    args = [
        str(viewer), str(model), *camera,
        "--grid=false", "--filename=false", "--loading-progress=false",
        "--command-script=" + str(script),
        "--output=" + str(temp_root / (name + ".png")),
    ]
    proc = subprocess.run(
        args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    text = proc.stdout.decode("utf-8", errors="replace")
    if expect_success and proc.returncode != 0:
        raise AssertionError(f"{name}: viewer failed ({proc.returncode}): {text}")
    if not expect_success and proc.returncode == 0:
        raise AssertionError(f"{name}: viewer unexpectedly succeeded: {text}")
    if not expect_success and proc.returncode < 0:
        raise AssertionError(f"{name}: viewer crashed with signal {-proc.returncode}: {text}")
    return text, extract_json_lines(text)


def check_step_mass(viewer, temp_root):
    model = ROOT / "testing/measurements/pair.step"
    camera = ["--resolution=800,800", "--camera-position=12,0,104",
              "--camera-focal-point=12,0,4", "--camera-view-up=0,1,0",
              "--camera-view-angle=30", "--camera-orthographic=false"]
    R, r, h, rho = 10.0, 5.123456, 4.0, 7850.0
    volume = math.pi * (R * R - r * r) * h
    area = 2 * math.pi * ((R + r) * h + R * R - r * r)
    mass = volume * rho * 1e-9
    ixx = mass * (3 * (R * R + r * r) + h * h) / 12
    izz = mass * (R * R + r * r) / 2
    for x, pick in ((0.0, "select_pick 300 400"), (24.0, "select_pick 500 400")):
        _, objects = run_viewer(viewer, model, temp_root,
                                [pick, "mass_properties", "mass_properties 7850"],
                                "mass_" + str(int(x)), camera)
        props = [o for o in objects if "geometry_source" in o]
        assert len(props) == 2, objects
        assert [prop["density_kg_m3"] for prop in props] == [None, rho]
        for prop in props:
            assert prop["geometry_source"] == "occt_solid"
            check_close(prop["volume_mm3"], volume, "volume_mm3")
            check_close(prop["surface_area_mm2"], area, "surface_area_mm2")
            for i, value in enumerate((x, 0.0, 2.0)):
                check_close(prop["centroid_mm"][i], value, f"centroid_{i}")
            if prop["density_kg_m3"] is None:
                assert prop["mass_kg"] is None and prop["inertia_kg_mm2"] is None
            else:
                check_close(prop["density_kg_m3"], rho, "density_kg_m3")
                check_close(prop["mass_kg"], mass, "mass_kg")
                inertia = prop["inertia_kg_mm2"]
                check_close(inertia["ixx"], ixx, "ixx")
                check_close(inertia["iyy"], ixx, "iyy")
                check_close(inertia["izz"], izz, "izz")
                for key in ("ixy", "ixz", "iyz"):
                    check_close(inertia[key], 0.0, key)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer", default=str(ROOT / "bin/f3d-clip"))
    args = parser.parse_args()
    viewer = Path(args.viewer).resolve()
    if not viewer.is_file():
        raise SystemExit(f"viewer not found: {viewer}")

    center = expected_properties(None)["centroid_mm"]
    camera = camera_args(center)
    matrix = box_matrix(10.0, 20.0, 30.0, 2.0, 3.0, 4.0, 45.0)

    with tempfile.TemporaryDirectory(prefix="mass-properties-") as temp_name:
        temp_root = Path(temp_name).resolve()
        check_step_mass(viewer, temp_root)
        print("PASS step-solid-mass")
        model, model_bin = write_box_gltf(temp_root, "box", matrix)
        original_gltf = model.read_bytes()
        original_bin = model_bin.read_bytes()

        # World matrix (scale + rotation + translation), unknown density and
        # explicit density in one script.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["measure_units mm", "select_pick 400 400",
             "mass_properties", "mass_properties 1000"],
            "world", camera)
        if len(objects) != 2:
            raise AssertionError(f"world: expected 2 JSON lines, got {objects!r}: {text}")
        check_properties(objects[0], expected_properties(None), "world-null")
        check_properties(objects[1], expected_properties(1000.0), "world-density")
        if model.read_bytes() != original_gltf or model_bin.read_bytes() != original_bin:
            raise AssertionError("world: model files were modified")
        print("PASS world-matrix-and-density", flush=True)

        # Input unit conversion to millimetres.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["measure_units cm", "select_pick 400 400", "mass_properties 1000"],
            "units-cm", camera)
        if len(objects) != 1:
            raise AssertionError(f"units-cm: expected 1 JSON line, got {objects!r}: {text}")
        check_properties(objects[0], expected_properties(1000.0, length_scale=10.0), "units-cm")
        print("PASS unit-conversion", flush=True)

        # Clipping does not truncate the original geometry.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["measure_units mm", "select_pick 400 400", "clip_axis +x",
             "mass_properties 1000"],
            "clip", camera)
        if len(objects) != 1:
            raise AssertionError(f"clip: expected 1 JSON line, got {objects!r}: {text}")
        check_properties(objects[0], expected_properties(1000.0), "clip")
        print("PASS clipping-keeps-original-geometry", flush=True)

        # Unknown input unit must fail with a readable hint about measure_units mm.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["select_pick 400 400", "mass_properties"],
            "unknown-unit", camera, expect_success=False)
        if objects:
            raise AssertionError(f"unknown-unit: unexpected JSON output: {objects!r}")
        if "measure_units mm" not in text:
            raise AssertionError(f"unknown-unit: missing measure_units hint: {text}")
        print("PASS unknown-unit", flush=True)

        # SolidWorks converter glTF (mm coordinates) auto-detects mm without opening
        # the measurement panel, but explicit measure_units model keeps it unknown.
        sw_model, _ = write_box_gltf(
            temp_root, "box-sw", matrix,
            generator="f3d-clip sw_convert (native OpenSW)")
        text, objects = run_viewer(
            viewer, sw_model, temp_root,
            ["select_pick 400 400", "mass_properties 1000"],
            "sw-auto-mm", camera)
        if len(objects) != 1:
            raise AssertionError(f"sw-auto-mm: expected 1 JSON line, got {objects!r}: {text}")
        check_properties(objects[0], expected_properties(1000.0), "sw-auto-mm")
        print("PASS sw-auto-mm", flush=True)

        text, objects = run_viewer(
            viewer, sw_model, temp_root,
            ["select_pick 400 400", "measure_units model", "mass_properties"],
            "sw-explicit-model", camera, expect_success=False)
        if objects:
            raise AssertionError(f"sw-explicit-model: unexpected JSON output: {objects!r}")
        if "输入单位未知" not in text and "measure_units mm" not in text:
            raise AssertionError(f"sw-explicit-model: missing unknown-unit error: {text}")
        print("PASS sw-explicit-model", flush=True)

        # No selection.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["measure_units mm", "mass_properties"],
            "no-selection", camera, expect_success=False)
        if objects:
            raise AssertionError(f"no-selection: unexpected JSON output: {objects!r}")
        if "选择" not in text and "单选" not in text:
            raise AssertionError(f"no-selection: missing readable error: {text}")
        print("PASS no-selection", flush=True)

        # Empty density argument vs invalid density values.
        for index, value in enumerate(["0", "-1", "abc", "1.5,2", "NaN", "inf", "1 2"]):
            text, objects = run_viewer(
                viewer, model, temp_root,
                ["measure_units mm", "select_pick 400 400",
                 "mass_properties " + value],
                f"bad-density-{index}", camera, expect_success=False)
            if objects:
                raise AssertionError(f"bad-density-{value}: unexpected JSON: {objects!r}")
            if "mass_properties" not in text:
                raise AssertionError(f"bad-density-{value}: missing command error: {text}")
            if not any(token in text for token in ("密度", "用法", "参数")):
                raise AssertionError(f"bad-density-{value}: missing readable error: {text}")
        print("PASS invalid-density", flush=True)

        # Non-closed geometry (missing +X face) must be rejected.
        open_model, _ = write_box_gltf(temp_root, "open-box", matrix, open_box=True)
        text, objects = run_viewer(
            viewer, open_model, temp_root,
            ["measure_units mm", "select_pick 400 400", "mass_properties 1000"],
            "open-box", camera, expect_success=False)
        if objects:
            raise AssertionError(f"open-box: unexpected JSON output: {objects!r}")
        if "无法估算体积与质量" not in text or "闭合" not in text:
            raise AssertionError(f"open-box: missing readable error: {text}")
        print("PASS non-closed-geometry", flush=True)

        # Scriptable selection bounds and strict argument parsing.
        for index, command in enumerate([
                "select_pick -1 0", "select_pick 99999 99999",
                "select_pick abc 0", "select_pick 400",
                "select_pick 400 400 extra"]):
            text, objects = run_viewer(
                viewer, model, temp_root, [command],
                f"bad-pick-{index}", camera, expect_success=False)
            if objects:
                raise AssertionError(f"{command}: unexpected JSON output: {objects!r}")
            if "select_pick" not in text:
                raise AssertionError(f"{command}: missing readable error: {text}")
        print("PASS select-pick-bounds", flush=True)

        # Picking empty space clears selection and subsequent estimation fails cleanly.
        text, objects = run_viewer(
            viewer, model, temp_root,
            ["measure_units mm", "select_pick 400 400", "select_pick 2 2",
             "mass_properties"],
            "pick-empty", camera, expect_success=False)
        if objects:
            raise AssertionError(f"pick-empty: unexpected JSON output: {objects!r}")
        if "选择" not in text and "单选" not in text:
            raise AssertionError(f"pick-empty: missing selection error: {text}")
        print("PASS select-pick-clears-selection", flush=True)

    print("ALL PASS", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
