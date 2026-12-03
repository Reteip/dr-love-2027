#!/usr/bin/env python3
"""Dr Love 2027 – simulator scene tool (stdlib only).

Pipeline:
  Fusion 360 script  ->  fusion_export.json   (raw geometry: LED paths/points, buttons, meshes, in mm)
  build              ->  wiring.json          (created once with defaults, then edited by hand)
                     ->  scene.json           (LEDs in WLED index order + meshes, used by the viewer)
  ledmap             ->  ledmap.json          (optional 2D map for WLED)
  segments           ->  segments.json        (WLED JSON state with one segment per strip)

Commands:
  python3 drlove_scene.py sample   <scene_dir>     generate a sample fusion_export.json (no Fusion needed)
  python3 drlove_scene.py build    <scene_dir>     fusion_export.json + wiring.json -> scene.json
  python3 drlove_scene.py ledmap   <scene_dir> [--plane xz] [--size 32]
  python3 drlove_scene.py segments <scene_dir>

Optional wiring fields:
  wearer: add the red lab coat / heart-patterned trousers reference person.
  placements: default + per-component Euler rotations (degrees) and translations
              (mm), applied only in the simulator, never in the Fusion source.
  mesh_guides: approximate strip centrelines from a named mesh when no LED path
               sketch exists. Validate real lengths, starts and wiring direction.
  button_meshes: map button names to a component/body mesh centre.
  lights: lights outside WLED (e.g. COB strips on their own driver). Each entry has
          meshes (name prefixes), mode ("strobe"), hz, color and a trigger
          {name, component, label, nearest_to}: in the viewer the lit meshes strobe while the
          trigger mesh (or its panel button) is held down. component is a prefix; with
          nearest_to the candidate closest to that mesh (e.g. a thumb) is used. Optional glow_through
          [{parts, covers, width_mm, spread_mm, depth_mm, ambient, max_mm}]: translucent white-PLA
          covers whose surface in front of the strip lights up white while the light is on. The strip
          is a loop shining perpendicular outward (strips only bend around their width axis); the lit
          band is width_mm wide with a soft spread_mm edge, up to depth_mm from the strip;
          ambient lights the whole cover evenly.
  controls: [{name, component, label, action}] make real button meshes clickable (hold = pressed).
            component must match exactly; action is {"ladder": [pad, button]} (pad 0 = STERNUM,
            1 = APEX), {"wled": button_index} or {"power": true}. The viewer pushes the mesh towards
            its housing (Knop_huis/Knop_kraag of the same component) while it is held; set
            "push": [x, y, z] when there is no housing mesh.
  display_offset on a strip: move its rendered emitters, not its CAD positions
                            (e.g. put matrix light above an opaque front panel).
"""
import argparse
import copy
import json
import math
import re
import sys
from pathlib import Path

LED_NAME_RE = re.compile(r"^LED_(?P<type>[A-Za-z0-9]+)_(?P<spec>\d+x\d+|\d+)_(?P<loc>.+)$")
PIXEL_RE = re.compile(r"^(?P<base>.+)_px(?P<idx>\d+)$")
PART_ORDER = ["rechts", "midden", "links"]


# ---------------------------------------------------------------- geometry helpers
def dist(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def lerp(a, b, t):
    return [x + (y - x) * t for x, y in zip(a, b)]


def polyline_length(pts):
    return sum(dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))


def chain_polylines(polys):
    """Join loose polylines (e.g. separate sketch curves) into one path by matching endpoints."""
    polys = [list(p) for p in polys if len(p) >= 2]
    if not polys:
        return []
    path = polys.pop(0)
    while polys:
        best = None
        for i, p in enumerate(polys):
            for at_end in (True, False):
                anchor = path[-1] if at_end else path[0]
                for flip in (False, True):
                    start = p[-1] if flip else p[0]
                    d = dist(anchor, start)
                    if best is None or d < best[0]:
                        best = (d, i, at_end, flip)
        _, i, at_end, flip = best
        p = polys.pop(i)
        if flip:
            p = p[::-1]
        if at_end:
            path = path + p[1:] if dist(path[-1], p[0]) < 1e-6 else path + p
        else:
            p = p[::-1]
            path = (p[:-1] if dist(p[-1], path[0]) < 1e-6 else p) + path
    return path


def sample_path(pts, pitch, count=None):
    """Place LEDs along a polyline: first LED half a pitch from the start."""
    total = polyline_length(pts)
    if count is None:
        count = max(1, int(total // pitch))
    targets = [pitch / 2 + k * pitch for k in range(count)]
    out, seg, acc = [], 0, 0.0
    for t in targets:
        t = min(t, total)
        while seg < len(pts) - 2 and acc + dist(pts[seg], pts[seg + 1]) < t:
            acc += dist(pts[seg], pts[seg + 1])
            seg += 1
        seglen = dist(pts[seg], pts[seg + 1]) or 1e-9
        out.append([round(v, 3) for v in lerp(pts[seg], pts[seg + 1], (t - acc) / seglen)])
    return out, total


# ---------------------------------------------------------------- naming
def parse_led_name(name):
    m = LED_NAME_RE.match(name)
    if not m:
        return None
    info = {"name": name, "type": m["type"], "spec": m["spec"], "loc": m["loc"]}
    if "x" in m["spec"]:
        w, h = m["spec"].split("x")
        info.update(kind="matrix", width=int(w), height=int(h))
        pm = PIXEL_RE.match(m["loc"])
        if pm:
            info.update(base=pm["base"], pixel=int(pm["idx"]))
        else:
            info.update(base=m["loc"], pixel=None)  # e.g. ..._Front_PCB (housing only)
    else:
        info.update(kind="strip", density=int(m["spec"]), pitch=1000.0 / int(m["spec"]))
    return info


def default_wiring(export):
    """Create a first wiring.json from the export. Edit it afterwards: order, reverse, counts, buttons."""
    strips, seen = [], set()
    entities = [e for e in export.get("leds", []) if parse_led_name(e["name"])]
    parsed = [parse_led_name(e["name"]) for e in entities]

    # Parts like Hoofd_rechts/_midden/_links that form one continuous strip.
    groups = {}
    for p in parsed:
        if p["kind"] != "strip":
            continue
        toks = p["loc"].rsplit("_", 1)
        if len(toks) == 2:
            groups.setdefault((p["type"], p["spec"], toks[0]), []).append((toks[1], p["name"]))
    for (typ, spec, base), parts in groups.items():
        if any(t == "midden" for t, _ in parts):
            parts.sort(key=lambda tp: PART_ORDER.index(tp[0]) if tp[0] in PART_ORDER else 99)
            strips.append({"name": base, "parts": [n for _, n in parts], "reverse": False})
            seen.update(n for _, n in parts)

    for p in parsed:
        if p["kind"] == "strip" and p["name"] not in seen:
            strips.append({"name": p["loc"], "parts": [p["name"]], "reverse": False})
            seen.add(p["name"])
    first = {p["name"]: i for i, p in enumerate(parsed)}
    strips.sort(key=lambda s: min(first[n] for n in s["parts"]))

    matrices = {}
    for p in parsed:
        if p["kind"] == "matrix" and p["pixel"] is not None:
            key = f"LED_{p['type']}_{p['spec']}_{p['base']}"
            matrices.setdefault(key, p)
    for key, p in matrices.items():
        strips.append({"name": p["base"], "matrix": key, "order": "index", "reverse": False})

    buttons = {b["name"]: i for i, b in enumerate(sorted(export.get("buttons", []), key=lambda b: b["name"]))}
    return {
        "_help": "Order of 'strips' inside an output = order on the data line. Outputs follow each other in WLED "
                 "(bus 0, bus 1, ...). 'reverse' flips a strip, 'count' overrides the LED count, "
                 "'buttons' maps Fusion button names to WLED button indices.",
        "outputs": [{"pin": 1, "strips": strips}],
        "buttons": buttons,
    }


# ---------------------------------------------------------------- build
def mesh_guide(mesh, guide):
    """Approximate a strip centreline from its CAD surface, never its longest edge."""
    points = sorted(set(tuple(mesh["positions"][i:i + 3])
                        for i in range(0, len(mesh["positions"]), 3)))
    if not points:
        raise ValueError(f"{mesh['name']}: lege mesh voor LED-pad")
    if guide["mode"] == "linear":
        parameters = [p[guide["axis"]] for p in points]
    elif guide["mode"] == "radial":
        cx, cy = guide["center"]
        angles = [math.atan2(p[1] - cy, p[0] - cx) % (2 * math.pi) for p in points]
        ordered = sorted(set(angles))
        gaps = [(ordered[(i + 1) % len(ordered)] + (2 * math.pi if i == len(ordered) - 1 else 0) - angle, i)
                for i, angle in enumerate(ordered)]
        _, index = max(gaps)
        start = ordered[(index + 1) % len(ordered)]
        parameters = [(angle - start) % (2 * math.pi) for angle in angles]
    else:
        raise ValueError(f"Onbekende mesh-guide: {guide['mode']}")
    low, high = min(parameters), max(parameters)
    if high - low < 1e-6:
        raise ValueError(f"{mesh['name']}: LED-pad heeft geen lengte")
    bins = [[] for _ in range(64)]
    for parameter, point in zip(parameters, points):
        i = min(len(bins) - 1, int((parameter - low) / (high - low) * len(bins)))
        bins[i].append(point)
    path = [[sum(p[k] for p in bucket) / len(bucket) for k in range(3)] for bucket in bins if bucket]
    if len(path) < 2:
        raise ValueError(f"{mesh['name']}: onvoldoende punten voor LED-pad")
    if guide.get("closed"):
        path.append(path[0])
    if guide["mode"] == "radial":
        length = polyline_length(path)
        path = [path[0]] + sample_path(path, length / 126, 126)[0] + [path[-1]]
    for _ in range(2 if guide["mode"] == "linear" else 1):
        source = path[:-1] if guide.get("closed") else path
        path = []
        for i, point in enumerate(source):
            if not guide.get("closed") and i in (0, len(source) - 1):
                path.append(point)
                continue
            neighbours = [source[(i + j) % len(source) if guide.get("closed")
                                 else min(len(source) - 1, max(0, i + j))] for j in range(-3, 4)]
            path.append([sum(p[k] * weight for p, weight in zip(neighbours, (1, 2, 3, 4, 3, 2, 1))) / 16
                         for k in range(3)])
        if guide.get("closed"):
            path.append(path[0])
    return path


def prepare_export(export, wiring):
    export = copy.deepcopy(export)
    for name, guide in wiring.get("mesh_guides", {}).items():
        meshes = [mesh for mesh in export["meshes"] if mesh["name"] == name]
        entities = [entity for entity in export["leds"] if entity["name"] == name]
        if len(meshes) != 1 or len(entities) != 1:
            raise ValueError(f"{name}: verwacht precies een mesh en een LED-entiteit")
        entities[0]["paths"] = [mesh_guide(meshes[0], guide)]
        entities[0]["path_source"] = "mesh_guide"
    for name, source in wiring.get("button_meshes", {}).items():
        meshes = [mesh for mesh in export["meshes"]
                  if mesh["name"] == source["name"] and mesh.get("component") == source["component"]]
        if len(meshes) != 1:
            raise ValueError(f"{name}: knop-mesh niet uniek gevonden")
        mesh = meshes[0]
        pos = [(min(mesh["positions"][k::3]) + max(mesh["positions"][k::3])) / 2 for k in range(3)]
        export["buttons"].append({"name": name, "component": mesh["component"], "pos": pos})
    placements = wiring.get("placements")
    if placements:
        for entity in export["leds"] + export["buttons"] + export["meshes"]:
            placement = placements.get("components", {}).get(entity.get("component"), placements["default"])
            angles = [math.radians(v) for v in placement.get("rotation", [0, 0, 0])]

            def transform(point):
                x, y, z = point
                a, b, c = angles
                y, z = y * math.cos(a) - z * math.sin(a), y * math.sin(a) + z * math.cos(a)
                x, z = x * math.cos(b) + z * math.sin(b), -x * math.sin(b) + z * math.cos(b)
                x, y = x * math.cos(c) - y * math.sin(c), x * math.sin(c) + y * math.cos(c)
                return [round(v + d, 3) for v, d in zip((x, y, z), placement["translation"])]

            if "pos" in entity:
                entity["pos"] = transform(entity["pos"])
            if "paths" in entity:
                entity["paths"] = [[transform(point) for point in path] for path in entity["paths"]]
            if "positions" in entity:
                entity["positions"] = [v for i in range(0, len(entity["positions"]), 3)
                                       for v in transform(entity["positions"][i:i + 3])]
        export["up"] = "z"
    return export


def _triangles(mesh):
    pos, idx = mesh["positions"], mesh["indices"]
    pts = [pos[i:i + 3] for i in range(0, len(pos), 3)]
    return [(pts[idx[i]], pts[idx[i + 1]], pts[idx[i + 2]]) for i in range(0, len(idx), 3)]


def _ray_hits(origin, direction, triangles):
    """Distances along direction at which the ray crosses triangles (Moller-Trumbore)."""
    hits = []
    for a, b, c in triangles:
        e1 = [b[k] - a[k] for k in range(3)]
        e2 = [c[k] - a[k] for k in range(3)]
        p = [direction[1] * e2[2] - direction[2] * e2[1], direction[2] * e2[0] - direction[0] * e2[2],
             direction[0] * e2[1] - direction[1] * e2[0]]
        det = sum(e1[k] * p[k] for k in range(3))
        if abs(det) < 1e-9:
            continue
        s = [origin[k] - a[k] for k in range(3)]
        u = sum(s[k] * p[k] for k in range(3)) / det
        if u < 0 or u > 1:
            continue
        q = [s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]]
        v = sum(direction[k] * q[k] for k in range(3)) / det
        if v < 0 or u + v > 1:
            continue
        t = sum(e2[k] * q[k] for k in range(3)) / det
        if t > 1e-6:
            hits.append(t)
    return hits


def _unit(v):
    n = math.sqrt(sum(c * c for c in v)) or 1
    return [c / n for c in v]


def _bbox(mesh):
    pos = mesh["positions"]
    return [min(pos[k::3]) for k in range(3)], [max(pos[k::3]) for k in range(3)]


def _inside(point, triangles):
    """Ray-parity point-in-mesh, majority vote over three skewed directions."""
    votes = sum(len(_ray_hits(point, d, triangles)) % 2
                for d in ([1, 0.0013, 0.0021], [0.0017, 1, 0.0011], [0.0019, 0.0007, 1]))
    return votes >= 2


def project_display(leds, strip_idx, meshes, surface):
    """Push a strip's emitters outward from its centroid onto the outer face of the named
    meshes (e.g. a light ring behind a translucent lid). Only the rendered 'd' changes."""
    names = set(surface["meshes"])
    solids = [_triangles(m) for m in meshes if m["name"] in names]
    triangles = [t for tris in solids for t in tris]
    own = [l for l in leds if l["s"] == strip_idx]
    centre = [sum(l["p"][k] for l in own) / len(own) for k in range(3)]
    moved, back = 0, surface.get("back_mm", 0)
    for led in own:
        out = [led["p"][k] - centre[k] for k in range(3)]
        length = math.sqrt(sum(v * v for v in out)) or 1
        out = [v / length for v in out]
        origin = [led["p"][k] - out[k] * back for k in range(3)]
        hits = sorted(t for t in _ray_hits(origin, out, triangles) if t <= surface.get("max_mm", 30) + back)
        # First exit from the shell, so parts further out (hinge knuckles) never carry LEDs.
        exit_t = next((t for t in hits if not any(
            _inside([origin[k] + out[k] * (t + 0.05) for k in range(3)], tris) for tris in solids)), None)
        if exit_t is not None:
            shift = exit_t - back
            if abs(shift) > surface.get("max_shift_mm", float("inf")):
                # Surface far beyond the emitter (hinge knuckle) or not its own (mirror holder).
                if surface.get("beyond") == "hide":
                    led["h"] = 1
                moved += 1
                continue
            led["d"] = [round(origin[k] + out[k] * (exit_t + surface.get("gap_mm", 1.5)), 2)
                        for k in range(3)]
            moved += 1
    return moved


def _sphere_dirs(n=42):
    golden = math.pi * (3 - math.sqrt(5))
    out = []
    for i in range(n):
        z = 1 - 2 * (i + 0.5) / n
        r = math.sqrt(1 - z * z)
        out.append([r * math.cos(golden * i), r * math.sin(golden * i), z])
    return out


def mark_hidden(leds, strips, meshes, reach=45, enclosed=0.9, windows=()):
    """Flag LEDs ('h': 1) whose rendered position lies inside a CAD body, or in a closed
    cavity (>= enclosed share of rays hit CAD within reach mm). Rays that leave through a
    translucent window mesh (e.g. the acrylic mirror) count as open."""
    window_tris = [t for mesh in windows if mesh.get("indices") for t in _triangles(mesh)]
    window_centres = [[(a + b) / 2 for a, b in zip(*_bbox(mesh))] for mesh in windows if mesh.get("indices")]
    solids = []
    for mesh in meshes:
        if mesh["name"].startswith("LED_") or not mesh.get("indices"):
            continue
        lo, hi = _bbox(mesh)
        solids.append((mesh["name"], lo, hi, mesh))
    cache, hidden, dirs = {}, {}, _sphere_dirs()

    def tris(name, mesh):
        key = id(mesh)
        if key not in cache:
            cache[key] = _triangles(mesh)
        return cache[key]

    for led in leds:
        offset = strips[led["s"]].get("display_offset", [0, 0, 0])
        q = led.get("d") or [led["p"][k] + offset[k] for k in range(3)]
        near = [(name, mesh) for name, lo, hi, mesh in solids
                if all(lo[k] - reach <= q[k] <= hi[k] + reach for k in range(3))]
        if window_tris and any(0 < h <= reach for c in window_centres
                               for h in _ray_hits(q, _unit([c[k] - q[k] for k in range(3)]), window_tris)):
            continue  # seen through a translucent window (acrylic mirror)
        found = [name for name, mesh in near
                 if all(lo <= v <= hi for lo, hi, v in zip(*_bbox(mesh), q)) and _inside(q, tris(name, mesh))]
        if not found and near:
            box = [[q[k] - reach for k in range(3)], [q[k] + reach for k in range(3)]]
            local = [(name, t) for name, mesh in near for t in tris(name, mesh)
                     if all(min(p[k] for p in t) <= box[1][k] and max(p[k] for p in t) >= box[0][k]
                            for k in range(3))]
            misses, names, allowed = 0, set(), (1 - enclosed) * len(dirs)
            for d in dirs:
                first = min((h for name, t in local for h in _ray_hits(q, d, [t]) if h <= reach), default=None)
                hit = None if first is None else next(
                    name for name, t in local if any(h == first for h in _ray_hits(q, d, [t])))
                if hit and window_tris and any(h < first for h in _ray_hits(q, d, window_tris)):
                    misses = len(dirs)  # light escapes through a window: visible
                    break
                if hit:
                    names.add(hit)
                else:
                    misses += 1
                    if misses > allowed:
                        break
            if misses <= allowed:
                found = sorted(names)
        if found:
            led["h"] = 1
            hidden.setdefault(led["s"], set()).update(found)
    return hidden


def build_scene(export, wiring):
    export = prepare_export(export, wiring)
    by_name = {e["name"]: e for e in export.get("leds", [])}
    leds, strips, warnings = [], [], []

    for out_idx, output in enumerate(wiring["outputs"]):
        for s in output["strips"]:
            positions = []
            info = {"name": s["name"], "output": out_idx, "pin": output.get("pin")}
            if "display_offset" in s:
                info["display_offset"] = s["display_offset"]
            if "display_surface" in s:
                info["_surface"] = s["display_surface"]
            if "matrix" in s:
                prefix = s["matrix"] + "_px"
                px = []
                for n, e in by_name.items():
                    if n.startswith(prefix):
                        p = parse_led_name(n)
                        px.append((p["pixel"], e["pos"]))
                px.sort()
                if s.get("order", "index") == "serpentine":
                    w = parse_led_name(prefix + "01")["width"]
                    rows = [px[i:i + w] for i in range(0, len(px), w)]
                    px = [q for r, row in enumerate(rows) for q in (row[::-1] if r % 2 else row)]
                positions = [pos for _, pos in px]
                matrix_info = parse_led_name(prefix + "01") if px else {}
                info.update(
                    type=matrix_info.get("type", "?"),
                    matrix=s["matrix"],
                    matrix_width=matrix_info.get("width", 0),
                    matrix_height=matrix_info.get("height", 0),
                )
                if not positions:
                    warnings.append(f"matrix {s['matrix']}: no pixels found")
            else:
                polys, pitch, typ = [], None, None
                for part in s["parts"]:
                    e = by_name.get(part)
                    if e is None:
                        warnings.append(f"strip part {part!r} not found in export")
                        continue
                    p = parse_led_name(part)
                    pitch, typ = p["pitch"], p["type"]
                    polys.append(chain_polylines(e["paths"]))
                    if e.get("path_source") == "mesh_guide":
                        warnings.append(f"{part}: LED-posities benaderd uit de CAD-mesh, controleer beginpunt en richting")
                    elif e.get("path_source") == "longest_edge":
                        warnings.append(f"{part}: onvolledig fallback-pad; voeg een benoemde schets of mesh-guide toe")
                if not polys:
                    continue
                path = chain_polylines(polys)
                positions, length = sample_path(path, pitch, s.get("count"))
                info.update(type=typ, length_mm=round(length, 1), pitch_mm=round(pitch, 3))
            if s.get("reverse"):
                positions = positions[::-1]
            info["start"] = len(leds)
            info["count"] = len(positions)
            for pos in positions:
                leds.append({"p": pos, "s": len(strips)})
            strips.append(info)

    button_ids = wiring.get("buttons", {})
    buttons = []
    for b in export.get("buttons", []):
        if b["name"] in button_ids:
            buttons.append({"name": b["name"], "id": button_ids[b["name"]], "p": b["pos"]})
        else:
            warnings.append(f"button {b['name']} has no id in wiring.json")

    meshes = export.get("meshes", [])
    for idx, info in enumerate(strips):
        surface = info.pop("_surface", None)
        if surface:
            moved = project_display(leds, idx, meshes, surface)
            if moved < info["count"]:
                warnings.append(f"{info['name']}: {info['count'] - moved} LED's niet op display-oppervlak")
    translucent = set(wiring.get("translucent_meshes", []))
    for mesh in meshes:
        if mesh["name"] in translucent:
            mesh["opacity"] = 0.35
    blockers = mark_hidden(leds, strips, [m for m in meshes if m["name"] not in translucent],
                           windows=[m for m in meshes if m["name"] in translucent])
    for idx, info in enumerate(strips):
        count = sum(1 for l in leds if l["s"] == idx and l.get("h"))
        if count:
            info["hidden"] = count
            names = ", ".join(sorted(blockers.get(idx, []))) or "uitstekende delen (bv. scharnieren)"
            warnings.append(f"{info['name']}: {count} LED's afgedekt door {names}")

    wearer = wiring.get("wearer", export.get("wearer", False))
    scene = {
        "units": "mm",
        "up": export.get("up", "z"),
        "source": export.get("source", ""),
        "strips": strips,
        "leds": leds,
        "buttons": buttons,
        "meshes": meshes,
        "notes": wiring.get("notes", []),
        "wearer": bool(wearer),
    }
    if wiring.get("wearer"):
        options = dict(wearer) if isinstance(wearer, dict) else {}
        prefixes = tuple(options.pop("drape_over", ()))
        if prefixes:
            options["drape"] = [m["positions"][i:i + 3] for m in scene["meshes"]
                                if m["name"].startswith(prefixes)
                                for i in range(0, len(m["positions"]), 3)]
        scene["meshes"].extend(wearer_meshes(**options))
    scene["lights"] = attach_lights(meshes, wiring.get("lights", []), warnings)
    scene["controls"] = attach_controls(meshes, wiring.get("controls", []), warnings)
    return scene, warnings


def _centre(mesh):
    p = mesh["positions"]
    return [(min(p[k::3]) + max(p[k::3])) / 2 for k in range(3)]


def attach_controls(meshes, controls, warnings):
    """Mark the mesh of each physical control so the viewer can press it; push = unit vector into the housing."""
    out = []
    for c in controls:
        hits = [m for m in meshes if m["name"] == c["name"] and m.get("component") == c["component"]]
        if len(hits) != 1:
            warnings.append(f"bediening {c.get('label', c['name'])}: mesh niet uniek gevonden")
            continue
        head = hits[0]
        housing = [m for m in meshes if m is not head and m.get("component") == head["component"]
                   and m["name"] in ("Knop_huis", "Knop_kraag")]
        push = c.get("push")
        if push is None and housing:
            a, b = _centre(head), _centre(housing[0])
            d = math.dist(a, b)
            if d > 1e-6:
                push = [round((b[k] - a[k]) / d, 4) for k in range(3)]
        head["control"] = len(out)
        out.append({"label": c.get("label", c["name"]), "action": c["action"], "push": push})
    return out


def attach_lights(meshes, lights, warnings):
    """Link non-WLED lights (e.g. COB on its own driver) to their meshes and trigger button."""
    out = []
    for idx, light in enumerate(lights):
        prefixes = tuple(light["meshes"])
        lit = [m for m in meshes if m["name"].startswith(prefixes)]
        trigger = light.get("trigger", {})
        hits = [m for m in meshes if m["name"] == trigger.get("name")
                and m.get("component", "").startswith(trigger.get("component", "\0"))]
        near = [m for m in meshes if m["name"] == trigger.get("nearest_to")]
        if hits and near:
            # e.g. the button closest to the thumb of the hand holding the pad
            target = near[0]["positions"]
            tc = [sum(target[i::3]) * 3 / len(target) for i in range(3)]
            hits = [min(hits, key=lambda m: math.dist(tc, [sum(m["positions"][i::3]) * 3 / len(m["positions"])
                                                            for i in range(3)]))]
        elif trigger.get("nearest_to"):
            warnings.append(f"licht {light['name']}: nearest_to {trigger['nearest_to']} niet gevonden")
        if not lit:
            warnings.append(f"licht {light['name']}: geen meshes gevonden voor {', '.join(prefixes)}")
        if trigger and len(hits) != 1:
            warnings.append(f"licht {light['name']}: triggerknop niet uniek gevonden")
            hits = []
        for m in lit:
            m["light"] = idx
        for m in hits:
            m["trigger"] = idx
        attach_glow(meshes, lit, light, idx, warnings)
        out.append({"name": light["name"], "mode": light.get("mode", "strobe"),
                    "hz": light.get("hz", 12), "color": light.get("color", [1, 1, 1]),
                    "label": trigger.get("label", trigger.get("name", "")),
                    "meshes": len(lit), "trigger": bool(hits)})
    return out


def attach_glow(meshes, lit, light, idx, warnings):
    """Translucent (white PLA) covers over a strip: mark them so the viewer lights them per pixel,
    brightest close to the strip. Each entry: {parts: [strip names], covers: [names], spread_mm, ambient}."""
    for g in light.get("glow_through", []):
        parts = [m for m in lit if m["name"] in g["parts"]]
        covers = [m for m in meshes if m["name"] in g["covers"]]
        if not parts or not covers:
            warnings.append(f"licht {light['name']}: glow_through {g['parts']} / {g['covers']} niet gevonden")
            continue
        points = sample_points(strip_edge_points(parts), 128)
        # a cover only glows from its nearest strip (both pads share the name Diffuser_pad_ring)
        for c in covers:
            cpts = list(zip(*[iter(c["positions"])] * 3))
            d = min(math.dist(cpts[i], p) for i in range(0, len(cpts), max(1, len(cpts) // 200)) for p in points)
            if d > g.get("max_mm", 40):
                continue
            c["glow"] = {"light": idx, "points": [[round(v, 1) for v in p] for p in points],
                         "dirs": loop_normals(parts, points),
                         "width": g.get("width_mm", 8) / 2, "spread": g.get("spread_mm", 4),
                         "depth": g.get("depth_mm", 25), "ambient": g.get("ambient", 0.0)}


def loop_normals(parts, points):
    """A strip can only bend around its width axis, never sideways in its own plane. A COB loop around
    a part is therefore a band standing on its edge that shines perpendicular outward against the wall.
    Per point: outward normal of the loop seen as a rounded rectangle in the loop plane (the thinnest
    axis), i.e. the vector from the nearest point of the inner core rectangle."""
    verts = [p for m in parts for p in zip(*[iter(m["positions"])] * 3)]
    lo = [min(v[a] for v in verts) for a in range(3)]
    hi = [max(v[a] for v in verts) for a in range(3)]
    thin = min(range(3), key=lambda a: hi[a] - lo[a])
    u, w = [a for a in range(3) if a != thin]
    c = [(lo[a] + hi[a]) / 2 for a in range(3)]
    half = {a: (hi[a] - lo[a]) / 2 for a in (u, w)}
    # corner radius: how far the straight outer sides stop short of the full extent
    r = 0.0
    for a, b in ((u, w), (w, u)):
        side = [v[b] for v in verts if v[a] >= hi[a] - 1.5]
        r = max(r, half[b] - (max(side) - min(side)) / 2)
    r = min(r, half[u], half[w]) + 1.0
    out = []
    for p in points:
        d = [0.0, 0.0, 0.0]
        for a in (u, w):
            q = p[a] - c[a]
            core = half[a] - r
            d[a] = q - max(-core, min(core, q))
        n = math.hypot(*d) or 1.0
        out.append([round(x / n, 3) for x in d])
    return out


def strip_edge_points(parts, step=4.0):
    """Points every ~step mm along all triangle edges, so long strips with few vertices
    (a COB strip is often just a handful of quads) are covered along their full length."""
    out = []
    for m in parts:
        pts = list(zip(*[iter(m["positions"])] * 3))
        idx = m["indices"]
        for t in range(0, len(idx) - 2, 3):
            for a, b in ((idx[t], idx[t + 1]), (idx[t + 1], idx[t + 2]), (idx[t + 2], idx[t])):
                pa, pb = pts[a], pts[b]
                k = max(1, int(math.dist(pa, pb) / step))
                out += [tuple(round(pa[j] + (pb[j] - pa[j]) * i / k, 1) for j in range(3)) for i in range(k + 1)]
    return out


def sample_points(pts, n):
    """Farthest-point sampling: n points spread evenly over a strip."""
    pts = list(dict.fromkeys(pts))
    chosen = [pts[0]]
    dist = [math.dist(p, chosen[0]) for p in pts]
    while len(chosen) < min(n, len(pts)):
        i = max(range(len(pts)), key=dist.__getitem__)
        chosen.append(pts[i])
        dist = [min(a, math.dist(p, pts[i])) for a, p in zip(dist, pts)]
    return chosen


# ---------------------------------------------------------------- ledmap / segments
def make_ledmap(scene, plane="xz", size=32):
    """Create a WLED map, placing an actual matrix before any trailing 1D LEDs."""
    matrices = [s for s in scene["strips"] if s.get("matrix_width")]
    if matrices:
        if len(matrices) != 1:
            raise ValueError("WLED ledmap generation supports exactly one matrix")
        matrix = matrices[0]
        width, height = matrix["matrix_width"], matrix["matrix_height"]
        start, count = matrix["start"], matrix["count"]
        if count != width * height:
            raise ValueError(f"{matrix['name']}: {count} LEDs do not fill its {width}x{height} matrix")

        matrix_cells = [-1] * count
        x_axis, y_axis = {"x": 0, "y": 1, "z": 2}[plane[0]], {"x": 0, "y": 1, "z": 2}[plane[1]]
        matrix_leds = scene["leds"][start:start + count]
        xs = sorted({round(led["p"][x_axis], 3) for led in matrix_leds})
        ys = sorted({round(led["p"][y_axis], 3) for led in matrix_leds}, reverse=True)
        if len(xs) != width or len(ys) != height:
            raise ValueError(f"{matrix['name']}: LED positions do not form a {width}x{height} grid on plane {plane}")

        x_index = {value: i for i, value in enumerate(xs)}
        y_index = {value: i for i, value in enumerate(ys)}
        for physical_index, led in enumerate(matrix_leds, start):
            x = x_index[round(led["p"][x_axis], 3)]
            y = y_index[round(led["p"][y_axis], 3)]
            cell = y * width + x
            if matrix_cells[cell] != -1:
                raise ValueError(f"{matrix['name']}: multiple LEDs occupy matrix cell ({x}, {y})")
            matrix_cells[cell] = physical_index
        if -1 in matrix_cells:
            raise ValueError(f"{matrix['name']}: one or more matrix cells have no LED")

        matrix_indices = set(range(start, start + count))
        tail = [i for i in range(len(scene["leds"])) if i not in matrix_indices]
        return {"width": width, "height": height, "map": matrix_cells + tail}, 0

    # For scenes without a physical matrix, project LEDs onto a grid for visualization.
    axes = {"x": 0, "y": 1, "z": 2}
    a, b = axes[plane[0]], axes[plane[1]]
    pts = [(l["p"][a], l["p"][b]) for l in scene["leds"]]
    minx, maxx = min(p[0] for p in pts), max(p[0] for p in pts)
    miny, maxy = min(p[1] for p in pts), max(p[1] for p in pts)
    spanx, spany = max(maxx - minx, 1e-6), max(maxy - miny, 1e-6)
    w = max(1, round(size * spanx / max(spanx, spany)))
    h = max(1, round(size * spany / max(spanx, spany)))
    if w * h < len(pts):
        raise ValueError(f"grid {w}x{h} is smaller than {len(pts)} LEDs; raise --size")
    grid, moved = [-1] * (w * h), 0
    for i, (x, y) in enumerate(pts):
        cx = min(w - 1, int((x - minx) / spanx * (w - 1) + 0.5))
        cy = min(h - 1, int((maxy - y) / spany * (h - 1) + 0.5))  # top row = highest point
        if grid[cy * w + cx] != -1:
            moved += 1
            free = [(abs(c % w - cx) ** 2 + abs(c // w - cy) ** 2, c) for c in range(w * h) if grid[c] == -1]
            _, c = min(free)
            cx, cy = c % w, c // w
        grid[cy * w + cx] = i
    return {"width": w, "height": h, "map": grid}, moved


def make_segments(scene):
    matrices = [s for s in scene["strips"] if s.get("matrix_width")]
    if matrices:
        matrix = matrices[0]
        width, height = matrix["matrix_width"], matrix["matrix_height"]
        segments = [{
            "id": 0, "start": 0, "stop": width, "startY": 0, "stopY": height,
            "n": matrix["name"],
        }]
        start = width * height
        for strip in scene["strips"]:
            if strip is matrix:
                continue
            segments.append({
                "id": len(segments), "start": start, "stop": start + strip["count"], "n": strip["name"],
            })
            start += strip["count"]
        if start != len(scene["leds"]):
            raise ValueError(f"segments cover {start} LEDs but scene contains {len(scene['leds'])}")
        return {"on": True, "seg": segments}

    segs = [{"id": i, "start": s["start"], "stop": s["start"] + s["count"], "n": s["name"]}
            for i, s in enumerate(scene["strips"])]
    return {"on": True, "seg": segs}


# ---------------------------------------------------------------- sample export
def _box(name, color, cx, cy, cz, sx, sy, sz):
    hx, hy, hz = sx / 2, sy / 2, sz / 2
    v = [[cx + dx * hx, cy + dy * hy, cz + dz * hz] for dx in (-1, 1) for dy in (-1, 1) for dz in (-1, 1)]
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    idx = []
    for q in f:
        idx += [q[0], q[1], q[2], q[0], q[2], q[3]]
    return {"name": name, "color": color, "positions": [c for p in v for c in p], "indices": idx}


def _sphere(name, color, cx, cy, cz, r, seg=24):
    pos, idx = [], []
    for i in range(seg + 1):
        th = math.pi * i / seg
        for j in range(seg + 1):
            ph = 2 * math.pi * j / seg
            pos += [cx + r * math.sin(th) * math.cos(ph), cy + r * math.sin(th) * math.sin(ph), cz + r * math.cos(th)]
    for i in range(seg):
        for j in range(seg):
            a, b = i * (seg + 1) + j, (i + 1) * (seg + 1) + j
            idx += [a, b, a + 1, b, b + 1, a + 1]
    return {"name": name, "color": color, "positions": [round(p, 2) for p in pos], "indices": idx}


def _arc(cx, cy, cz, r, a0, a1, plane="xy", n=48):
    pts = []
    for k in range(n + 1):
        a = a0 + (a1 - a0) * k / n
        if plane == "xy":
            pts.append([cx + r * math.cos(a), cy + r * math.sin(a), cz])
        else:  # xz
            pts.append([cx + r * math.cos(a), cy, cz + r * math.sin(a)])
    return pts


def _ellipsoid(name, color, center, radii):
    mesh = _sphere(name, color, 0, 0, 0, 100, seg=32)
    mesh["positions"] = [
        round(value * radii[i % 3] / 100 + center[i % 3], 2)
        for i, value in enumerate(mesh["positions"])
    ]
    return mesh


def _tube(name, color, points, radius, sides=8):
    radii = radius if isinstance(radius, (list, tuple)) else [radius] * len(points)
    positions, indices = [], []
    for i, point in enumerate(points):
        before, after = points[max(0, i - 1)], points[min(len(points) - 1, i + 1)]
        tangent = [b - a for a, b in zip(before, after)]
        length = math.sqrt(sum(v * v for v in tangent))
        tangent = [v / length for v in tangent]
        reference = [0, 0, 1] if abs(tangent[2]) < 0.9 else [0, 1, 0]
        u = [tangent[1] * reference[2] - tangent[2] * reference[1],
             tangent[2] * reference[0] - tangent[0] * reference[2],
             tangent[0] * reference[1] - tangent[1] * reference[0]]
        length = math.sqrt(sum(v * v for v in u))
        u = [v / length for v in u]
        v = [tangent[1] * u[2] - tangent[2] * u[1],
             tangent[2] * u[0] - tangent[0] * u[2],
             tangent[0] * u[1] - tangent[1] * u[0]]
        for j in range(sides):
            angle = 2 * math.pi * j / sides
            positions.extend(round(point[k] + radii[i] * (math.cos(angle) * u[k] + math.sin(angle) * v[k]), 2)
                             for k in range(3))
            if i:
                a, b = (i - 1) * sides + j, i * sides + j
                c, d = (i - 1) * sides + (j + 1) % sides, i * sides + (j + 1) % sides
                indices.extend([a, b, c, c, b, d])
    return {"name": name, "color": color, "positions": positions, "indices": indices}


def _loft(name, color, sections, start=0, end=2 * math.pi, segments=48):
    positions, indices = [], []
    for i, (cx, cy, z, rx, ry) in enumerate(sections):
        for j in range(segments + 1):
            angle = start + (end - start) * j / segments
            positions.extend([round(cx + rx * math.cos(angle), 2),
                              round(cy + ry * math.sin(angle), 2), z])
            if i and j < segments:
                a, b = (i - 1) * (segments + 1) + j, i * (segments + 1) + j
                indices.extend([a, a + 1, b, a + 1, b + 1, b])
    return {"name": name, "color": color, "positions": positions, "indices": indices}


def _panel(name, color, points):
    return {"name": name, "color": color, "positions": [v for p in points for v in p],
            "indices": [v for i in range(1, len(points) - 1) for v in (0, i, i + 1)]}


def _heart(name, color, center, tangent, width, height):
    points = [center]
    for i in range(40):
        t = 2 * math.pi * i / 40
        x = math.sin(t) ** 3 * width / 2
        z = (13 * math.cos(t) - 5 * math.cos(2 * t) -
             2 * math.cos(3 * t) - math.cos(4 * t)) / 17 * height / 2
        points.append([center[0] + tangent[0] * x, center[1] + tangent[1] * x, center[2] + z])
    return {"name": name, "color": color, "positions": [round(v, 2) for p in points for v in p],
            "indices": [v for i in range(40) for v in (0, i + 1, (i + 1) % 40 + 1)]}


def _merge_meshes(name, color, meshes):
    positions, indices = [], []
    for mesh in meshes:
        offset = len(positions) // 3
        indices.extend(i + offset for i in mesh["indices"])
        positions.extend(mesh["positions"])
    return {"name": name, "color": color, "positions": positions, "indices": indices}


def _section_at(sections, z):
    """Interpolated (cx, cy, z, rx, ry) of a loft profile at height z."""
    for lo, hi in zip(sections, sections[1:]):
        if lo[2] <= z <= hi[2]:
            return lerp(lo, hi, (z - lo[2]) / (hi[2] - lo[2]))
    return list(sections[0] if z < sections[0][2] else sections[-1])


def _table(pairs, z):
    for (z0, v0), (z1, v1) in zip(pairs, pairs[1:]):
        if z0 <= z <= z1:
            return v0 + (v1 - v0) * (z - z0) / (z1 - z0)
    return pairs[0][1] if z < pairs[0][0] else pairs[-1][1]


class _Coat:
    """Open lab coat around a loft profile. Angle u is measured from the front (-Y) towards +X.
    drape: points (e.g. harness straps) the cloth must lie over, with clearance mm."""

    def __init__(self, sections, opening, drape=(), clearance=5):
        self.sections, self.opening, self.clearance = sections, opening, clearance
        self.buckets = {}
        for p in drape:
            cx, cy, _, rx, ry = _section_at(sections, p[2])
            nx, ny = (p[0] - cx) / rx, (p[1] - cy) / ry
            self.buckets.setdefault(int(p[2] // 10), []).append(
                (p[2], math.atan2(ny, nx), math.hypot(nx, ny)))

    def edge(self, z):
        return _table(self.opening, z)

    def point(self, z, u, offset=0.0):
        cx, cy, _, rx, ry = _section_at(self.sections, z)
        theta = u - math.pi / 2
        c, s = math.cos(theta), math.sin(theta)
        radius = math.hypot(rx * c, ry * s)
        scale = 1.0
        for key in range(int(z // 10) - 3, int(z // 10) + 4):
            for pz, pt, ps in self.buckets.get(key, ()):
                dang = (pt - theta + math.pi) % (2 * math.pi) - math.pi
                if abs(dang) < 0.3:
                    scale = max(scale, ps + self.clearance / radius
                                - 0.06 * (((pz - z) / 18) ** 2 + (dang / 0.12) ** 2))
        scale = min(scale, 1.3) + offset / radius
        return [round(cx + rx * scale * c, 2), round(cy + ry * scale * s, 2), round(z, 2)]

    def patch(self, name, color, z0, z1, u_range, offset=0.0, rows=None, cols=24):
        """Surface between heights z0..z1; u_range(z) -> (u0, u1)."""
        rows = rows or max(2, int(abs(z1 - z0) / 12))
        positions, indices = [], []
        for i in range(rows + 1):
            z = z0 + (z1 - z0) * i / rows
            u0, u1 = u_range(z)
            for j in range(cols + 1):
                positions.extend(self.point(z, u0 + (u1 - u0) * j / cols, offset))
                if i and j:
                    a, b = (i - 1) * (cols + 1) + j - 1, i * (cols + 1) + j - 1
                    indices.extend([a, b, a + 1, a + 1, b, b + 1])
        return {"name": name, "color": color, "positions": positions, "indices": indices}


HEAD_SECTIONS = [(0, -8, 1557, 25, 30), (0, -8, 1573, 49, 57), (0, -1, 1600, 64, 77),
                 (0, 0, 1640, 73, 91), (0, 1, 1690, 75, 96), (0, 3, 1731, 63, 83),
                 (0, 4, 1760, 38, 52), (0, 4, 1774, 2, 3)]


def _head_at(z):
    for lo, hi in zip(HEAD_SECTIONS, HEAD_SECTIONS[1:]):
        if lo[2] <= z <= hi[2]:
            return lerp(lo, hi, (z - lo[2]) / (hi[2] - lo[2]))
    return HEAD_SECTIONS[0] if z < HEAD_SECTIONS[0][2] else HEAD_SECTIONS[-1]


def _beard(name, color, offset=2.5, columns=40, rows=10):
    """Short beard shell that follows the jaw: low under the mouth, up to the ears."""
    positions, indices = [], []
    for i in range(columns + 1):
        angle = math.pi + 0.08 + (math.pi - 0.16) * i / columns
        side = abs(math.cos(angle))
        top = 1597 + 55 * side ** 1.6
        for j in range(rows + 1):
            z = 1552 + (top - 1552) * j / rows
            cx, cy, _, rx, ry = _head_at(z)
            positions.extend([round(cx + (rx + offset) * math.cos(angle), 2),
                              round(cy + (ry + offset) * math.sin(angle), 2), round(z, 2)])
            if i and j:
                a, b = (i - 1) * (rows + 1) + j - 1, i * (rows + 1) + j - 1
                indices.extend([a, b, a + 1, a + 1, b, b + 1])
    return {"name": name, "color": color, "positions": positions, "indices": indices}


def _limb(name, color, points, radii, sides=20):
    """Tube through points with one radius per point (sleeves, forearms, fingers)."""
    return _tube(name, color, points, list(radii), sides)


def _spline(points, steps=10):
    """Catmull-Rom through points (end points repeated)."""
    pts = [points[0]] + list(points) + [points[-1]]
    out = []
    for i in range(1, len(pts) - 2):
        p0, p1, p2, p3 = pts[i - 1:i + 3]
        for s in range(steps):
            t = s / steps
            out.append([0.5 * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t * t +
                               (-a + 3 * b - 3 * c + d) * t ** 3)
                        for a, b, c, d in zip(p0, p1, p2, p3)])
    out.append(list(points[-1]))
    return out


def _gripping_arm(side, sign, grip, red, cuff, skin):
    """Bent arm whose hand wraps a vertical bar; grip = outer face centre of the bar."""
    gx, gy, gz = grip
    shoulder, elbow = [sign * 190, 0, 1425], [gx + sign * 125, gy + 220, gz - 25]
    wrist = [gx + sign * 30, gy + 62, gz]
    cuff_end = lerp(elbow, wrist, 0.82)
    sleeve = _spline([shoulder, [sign * 250, 25, 1330], elbow, cuff_end], 8)
    radii = [lerp([56], [40], i / (len(sleeve) - 1))[0] for i in range(len(sleeve))]
    meshes = [
        _limb(f"Labjas_mouw_{side}", red, sleeve, radii),
        _limb(f"Labjas_manchet_{side}", cuff,
              [lerp(elbow, wrist, 0.78), cuff_end], [41, 41]),
        _limb(f"Persoon_pols_{side}", skin, [lerp(elbow, wrist, 0.8), wrist], [29, 26]),
        _ellipsoid(f"Persoon_hand_{side}", skin, [gx + sign * 15, gy + 12, gz], [12, 50, 40]),
    ]
    for finger, dz in enumerate((-27, -9, 9, 27)):
        z = gz + dz
        meshes.append(_limb(f"Persoon_vinger_{side}_{finger}", skin, _spline(
            [[gx + sign * 15, gy - 30, z], [gx + sign * 4, gy - 37, z],
             [gx - sign * 9, gy - 32, z], [gx - sign * 17, gy - 18 + abs(dz) / 4, z]], 4),
            [9] * 13))
    meshes.append(_limb(f"Persoon_duim_{side}", skin, _spline(
        [[gx + sign * 16, gy + 30, gz + 36], [gx + sign * 4, gy + 34, gz + 42],
         [gx - sign * 9, gy + 28, gz + 38]], 4), [11] * 9))
    return meshes


COAT_SECTIONS = [(0, 8, 760, 184, 110), (0, 7, 850, 183, 115), (0, 5, 1010, 171, 113),
                 (0, 3, 1170, 172, 115), (0, 0, 1350, 193, 115), (0, 0, 1435, 209, 99),
                 (0, 0, 1473, 160, 78), (0, 0, 1500, 128, 66), (0, 1, 1522, 96, 56),
                 (0, 2, 1538, 54, 50)]
# Half-opening angle from the front: open over belly and chest, narrowing towards the collar.
COAT_OPENING = [(760, 0.74), (1170, 0.76), (1300, 0.62), (1350, 0.55), (1435, 0.44),
                (1473, 0.47), (1500, 0.5), (1538, 0.7)]


def wearer_meshes(grips=None, drape=()):
    """Photo-inspired clothing, not a scan or an exact likeness. Z up, front -Y.

    grips: optional {"links"|"rechts": [x, y, z]} outer face centre of a vertical bar
    (e.g. the defib pad hoop) that the hand holds; otherwise the arms hang down.
    drape: points (harness straps) the open coat lies over.
    """
    skin, red = [0.74, 0.47, 0.38], [0.55, 0.012, 0.025]
    pants, hearts, white = [0.43, 0.012, 0.035], [0.95, 0.66, 0.73], [0.78, 0.79, 0.77]
    grey, cuff = [0.46, 0.44, 0.42], [0.38, 0.008, 0.015]
    grips = grips or {}
    coat = _Coat(COAT_SECTIONS, COAT_OPENING, drape)
    lapel = lambda z: 0.32 * max(0.0, min(1.0, (z - 1330) / 110))
    meshes = [
        coat.patch("Rode_labjas", red, 760, 1538,
                   lambda z: (coat.edge(z), 2 * math.pi - coat.edge(z)), rows=96, cols=120),
        _loft("Persoon_shirt", [0.58, 0.38, 0.22],
              [(0, 0, 945, 145, 90), (0, 0, 1050, 160, 105), (0, 0, 1200, 165, 109),
               (0, 0, 1350, 183, 108), (0, 0, 1445, 194, 86), (0, 0, 1480, 125, 68),
               (0, 0, 1510, 46, 43)]),
        _loft("Rode_broek_taille", pants,
              [(0, 0, 860, 148, 88), (0, 0, 925, 160, 98), (0, 0, 995, 157, 97),
               (0, 0, 1030, 151, 92)]),
        _ellipsoid("Persoon_nek", skin, [0, 2, 1516], [43, 44, 64]),
        _loft("Persoon_hoofd", skin, HEAD_SECTIONS),
        _ellipsoid("Persoon_neusbrug", skin, [0, -88, 1652], [9, 14, 24]),
        _ellipsoid("Persoon_neuspunt", skin, [0, -102, 1638], [14, 12, 9]),
        _ellipsoid("Persoon_mond", [0.32, 0.12, 0.10], [0, -80, 1608], [23, 3, 3]),
        _beard("Persoon_baard", grey),
        _limb("Persoon_snor", grey, _spline(
            [[-30, -76, 1598], [-25, -84, 1614], [0, -91, 1620],
             [25, -84, 1614], [30, -76, 1598]], 5), [3.5 + 2.5 * math.sin(math.pi * i / 20) for i in range(21)]),
    ]
    for side, sign in (("links", -1), ("rechts", 1)):
        meshes.extend([
            coat.patch(f"Labjas_revers_{side}", [0.67, 0.018, 0.033], 1330, 1538,
                       (lambda z: (coat.edge(z), coat.edge(z) + lapel(z))) if sign > 0 else
                       (lambda z: (2 * math.pi - coat.edge(z) - lapel(z), 2 * math.pi - coat.edge(z))),
                       offset=2.5, cols=8),
            coat.patch(f"Labjas_zak_{side}", [0.59, 0.015, 0.029], 890, 975,
                       lambda z, c=(1.15 if sign > 0 else 2 * math.pi - 1.15): (c - 0.25, c + 0.25),
                       offset=2, cols=10),
            coat.patch(f"Labjas_zaknaad_{side}", [0.77, 0.035, 0.045], 973, 977,
                       lambda z, c=(1.15 if sign > 0 else 2 * math.pi - 1.15): (c - 0.25, c + 0.25),
                       offset=3, rows=1, cols=10),
            _ellipsoid(f"Persoon_oor_{side}", skin, [sign * 74, 0, 1653], [10, 19, 28]),
            _ellipsoid(f"Persoon_oogwit_{side}", [0.83, 0.82, 0.77],
                       [sign * 29, -85, 1665], [12, 5, 6]),
            _ellipsoid(f"Persoon_iris_{side}", [0.065, 0.11, 0.13],
                       [sign * 29, -90, 1665], [4, 2, 4]),
            _tube(f"Persoon_wenkbrauw_{side}", [0.15, 0.10, 0.08],
                  [[sign * 16, -86, 1679], [sign * 28, -88, 1682], [sign * 42, -83, 1679]], 2),
            _loft(f"Witte_schoenzool_{side}", [0.9, 0.9, 0.87],
                  [(sign * 86, -37, 7, 47, 105), (sign * 86, -37, 23, 49, 108),
                   (sign * 86, -37, 31, 48, 106)]),
            _ellipsoid(f"Witte_schoen_{side}", white, [sign * 86, -30, 48], [47, 101, 34]),
        ])
        if side in grips:
            meshes.extend(_gripping_arm(side, sign, grips[side], red, cuff, skin))
        else:
            meshes.extend([
                _loft(f"Labjas_mouw_{side}", red,
                      [(sign * 235, -12, 1010, 38, 39), (sign * 240, -8, 1050, 41, 43),
                       (sign * 237, -4, 1150, 44, 46), (sign * 225, 0, 1235, 48, 48),
                       (sign * 214, 0, 1340, 55, 56), (sign * 200, 1, 1430, 57, 57),
                       (sign * 177, 2, 1460, 39, 43)]),
                _loft(f"Labjas_manchet_{side}", cuff,
                      [(sign * 235, -12, 1003, 39, 40), (sign * 236, -12, 1020, 40, 41)]),
                _ellipsoid(f"Persoon_hand_{side}", skin, [sign * 236, -16, 972], [28, 20, 42]),
                _ellipsoid(f"Persoon_duim_{side}", skin, [sign * 212, -29, 970], [12, 13, 25]),
            ])
            for finger in range(4):
                meshes.append(_ellipsoid(f"Persoon_vinger_{side}_{finger}", skin,
                                         [sign * (219 + finger * 10), -18, 937 + abs(finger - 1.5) * 4],
                                         [5.5, 9, 24 - abs(finger - 1.5) * 3]))
        for lace in range(4):
            y = -50 + lace * 13
            meshes.append(_tube(f"Schoenveter_{side}_{lace}", [0.94, 0.94, 0.92],
                                [[sign * 86 - 18, y, 77], [sign * 86 + 18, y + 5, 77]], 1.5))
        sections = [(sign * 86, 0, 65, 40, 43), (sign * 86, 0, 130, 44, 46),
                    (sign * 88, 0, 290, 51, 53), (sign * 87, -4, 470, 55, 57),
                    (sign * 85, -7, 545, 57, 58), (sign * 82, 0, 690, 70, 72),
                    (sign * 78, 0, 850, 78, 83), (sign * 76, 0, 930, 79, 86)]
        meshes.append(_loft(f"Rode_broekspijp_{side}", pants, sections))
        decals = []
        for row, z in enumerate(range(150, 925, 78)):
            lo, hi = next((a, b) for a, b in zip(sections, sections[1:]) if a[2] <= z <= b[2])
            cx, cy, _, rx, ry = lerp(lo, hi, (z - lo[2]) / (hi[2] - lo[2]))
            for col in range(7):
                angle = -math.pi / 2 + col * 2 * math.pi / 7 + (row % 2) * math.pi / 7
                tangent = [-rx * math.sin(angle), ry * math.cos(angle)]
                length = math.hypot(*tangent)
                tangent = [v / length for v in tangent]
                center = [cx + (rx + 2.5) * math.cos(angle), cy + (ry + 2.5) * math.sin(angle), z]
                decals.append(_heart("", hearts, center, tangent, 17, 20))
        meshes.append(_merge_meshes(f"Hartjes_broek_{side}", hearts, decals))
    for z in range(830, 1240, 75):
        meshes.append(_ellipsoid(f"Labjasknoop_{z}", [0.28, 0.003, 0.01],
                                 coat.point(z, 2 * math.pi - coat.edge(z) - 0.09, 3), [5, 5, 5]))
    return meshes


def sample_export():
    """Schematic wearer and chest-mounted defibrillator; keep existing WLED indices.

    Z is up, -Y is forward. COB is illustrative geometry, not an addressable
    strip: its wiring and control channel still need to be specified.
    """
    leds, meshes = [], wearer_meshes()
    for side, sign in (("links", -1), ("rechts", 1)):
        points = [[sign * 88, -125, 1428], [sign * 88, -110, 1470],
                  [sign * 88, -65, 1510], [sign * 88, 5, 1520],
                  [sign * 88, 90, 1480], [sign * 88, 116, 1370],
                  [sign * 88, 120, 1155]]
        meshes.append(_loft(f"Draagband_{side}", [0.025, 0.025, 0.03],
                            [(x, y, z, 13, 3) for x, y, z in points]))
    meshes.append(_loft("Harnas_middelband", [0.025, 0.025, 0.03],
                        [(0, 2, 1143, 177, 118), (0, 2, 1170, 177, 118)]))

    # Original 726 mm top perimeter; the front faces the viewer (-Y).
    w, d = 250.0, 113.0
    meshes.append(_box("Defibrillator_bak", [0.62, 0.08, 0.19], 0, -185, 1330, w, d, 200))
    meshes.append(_box("Defibrillator_front", [0.8, 0.82, 0.8], 0, -243, 1330, 230, 4, 176))
    rect = [[-w / 2, -185 - d / 2, 1433], [w / 2, -185 - d / 2, 1433],
            [w / 2, -185 + d / 2, 1433], [-w / 2, -185 + d / 2, 1433],
            [-w / 2, -185 - d / 2, 1433]]
    leds.append({"name": "LED_WS2813_60_Bak_rondom", "paths": [rect[:3], rect[2:]]})
    meshes.append(_tube("COB_borstzijde_schematisch", [1.0, 0.58, 0.2],
                        [[-118, -130, 1235], [-118, -215, 1235], [118, -215, 1235],
                         [118, -130, 1235], [-118, -130, 1235]], 3))
    for side, sign in (("links", -1), ("rechts", 1)):
        meshes.append(_box(f"Pad_{side}", [0.72, 0.76, 0.78], sign * 180, -192, 1320, 70, 26, 130))
        meshes.append(_box(f"Pad_handgreep_{side}", [0.13, 0.15, 0.19], sign * 180, -215, 1320, 20, 22, 88))
        meshes.append(_tube(f"Pad_kabel_{side}", [0.12, 0.12, 0.14],
                            [[sign * 100, -180, 1240], [sign * 130, -185, 1160],
                             [sign * 215, -185, 1150], [sign * 230, -185, 1220],
                             [sign * 180, -192, 1255]], 4))

    r = 130 / math.pi
    leds.append({"name": "LED_WS2813_144_Schouder_rechts", "paths": [_arc(170, -50, 1455, r, 0, math.pi, "xz")]})
    leds.append({"name": "LED_WS2813_144_Schouder_links", "paths": [_arc(-170, -50, 1455, r, math.pi, 0, "xz")]})
    rh = 501 / (2 * math.pi)
    meshes.append(_tube("Hoofdband_schematisch", [0.18, 0.11, 0.16],
                        _arc(0, 0, 1696, rh - 2, 0, 2 * math.pi), 5))
    a_r, a_m = 205 / rh, 91 / rh
    a0 = -math.pi / 2 - a_m / 2
    leds.append({"name": "LED_WS2813_144_Hoofd_rechts", "paths": [_arc(0, 0, 1700, rh, a0 - a_r, a0)]})
    leds.append({"name": "LED_WS2813_144_Hoofd_midden", "paths": [_arc(0, 0, 1700, rh, a0, a0 + a_m)]})
    leds.append({"name": "LED_WS2813_144_Hoofd_links", "paths": [_arc(0, 0, 1700, rh, a0 + a_m, a0 + a_m + a_r)]})
    meshes.append(_box("LED_WS2812B_8x8_Front_PCB", [0.04, 0.05, 0.06], 0, -247, 1330, 68, 3, 68))
    for k in range(64):
        row, col = divmod(k, 8)
        leds.append({"name": f"LED_WS2812B_8x8_Front_px{k + 1:02d}", "pos": [-28 + col * 8, -250, 1358 - row * 8]})
    buttons = [{"name": "BTN_Links", "pos": [-85, -250, 1285]}, {"name": "BTN_Rechts", "pos": [85, -250, 1285]}]
    for bt in buttons:
        meshes.append(_box(bt["name"], [0.9, 0.9, 0.2], bt["pos"][0], bt["pos"][1] + 1, bt["pos"][2], 16, 4, 16))
    return {"units": "mm", "up": "z", "source": "sample", "wearer": True,
            "leds": leds, "buttons": buttons, "meshes": meshes}


# ---------------------------------------------------------------- CLI
def load(p):
    return json.loads(Path(p).read_text())


def save(p, data, compact=False):
    Path(p).write_text(json.dumps(data, separators=(",", ":")) if compact else json.dumps(data, indent=2))
    print(f"wrote {p}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["sample", "build", "ledmap", "segments"])
    ap.add_argument("scene_dir", type=Path)
    ap.add_argument("--plane", default="xz", help="projection plane for ledmap (xz = front view when z is up)")
    ap.add_argument("--size", type=int, default=32, help="ledmap grid size (longest side)")
    args = ap.parse_args(argv)
    d = args.scene_dir
    d.mkdir(parents=True, exist_ok=True)

    if args.command == "sample":
        save(d / "fusion_export.json", sample_export(), compact=True)
        args.command = "build"

    if args.command == "build":
        export = load(d / "fusion_export.json")
        wpath = d / "wiring.json"
        if not wpath.exists():
            save(wpath, default_wiring(export))
        scene, warnings = build_scene(export, load(wpath))
        save(d / "scene.json", scene, compact=True)
        for s in scene["strips"]:
            extra = f"  {s['length_mm']} mm" if "length_mm" in s else ""
            print(f"  [{s['start']:4d}..{s['start'] + s['count'] - 1:4d}] {s['name']:<16} {s['count']:4d} x {s['type']}{extra}")
        print(f"  total {len(scene['leds'])} LEDs, {len(scene['buttons'])} buttons")
        for w in warnings:
            print(f"  WARNING: {w}", file=sys.stderr)

    elif args.command == "ledmap":
        scene = load(d / "scene.json")
        try:
            lm, moved = make_ledmap(scene, args.plane, args.size)
        except ValueError as e:
            sys.exit(str(e))
        save(d / "ledmap.json", lm, compact=True)
        cells, n = lm["width"] * lm["height"], len(scene["leds"])
        if any(s.get("matrix_width") for s in scene["strips"]):
            print(f"  matrix {lm['width']}x{lm['height']} plus {len(lm['map']) - cells} trailing LEDs")
        else:
            print(f"  grid {lm['width']}x{lm['height']} = {cells} cells for {n} LEDs ({moved} moved to a free neighbour cell)")
        if cells > n:
            print(f"  NOTE: WLED only reads as many map entries as it has LEDs. Add a virtual (network) bus "
                  f"of {cells - n} LEDs after the real ones, otherwise the bottom of the map is cut off.")

    elif args.command == "segments":
        save(d / "segments.json", make_segments(load(d / "scene.json")))


if __name__ == "__main__":
    main()
