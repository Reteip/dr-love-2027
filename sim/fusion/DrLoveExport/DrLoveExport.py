"""Dr Love 2027 – Fusion 360 export for the LED simulator.

Naming in Fusion (body, component or sketch name):
  LED_<type>_<per-meter>_<location>[_<part>]   strip, e.g. LED_WS2813_144_Hoofd_midden
      path = curves of a sketch with that name; otherwise the longest edge of a body with that name
  LED_<type>_<W>x<H>_<location>_pxNN           matrix pixel (body/component centre or sketch point)
  LED_<type>_<W>x<H>_<location>_PCB            matrix board, exported as a normal part
  BTN_<name>                                   push button (centre of body/component or sketch point)
Everything else that is visible is exported as a mesh with its appearance colour.

Output: <this folder>/../../scenes/<design name>/fusion_export.json  (all coordinates in mm)
Then run:  python3 sim/tools/drlove_scene.py build sim/scenes/<design name>

For a non-interactive, read-only MCP export, call collect_export() and write its
return value to fusion_export.json. No document objects or visibility are changed.
Use collect_export(include_hidden_leds=True) to include hidden pixel markers as
position metadata; hidden hardware meshes are still excluded.
"""
import json
import os
import re
import traceback

import adsk.core
import adsk.fusion

LED_RE = re.compile(r"^LED_[A-Za-z0-9]+_(\d+x\d+|\d+)_.+$")
PIXEL_RE = re.compile(r"^LED_[A-Za-z0-9]+_\d+x\d+_.+_px\d+$")
BTN_RE = re.compile(r"^BTN_.+$")
CM_TO_MM = 10.0
STROKE_TOL_CM = 0.02


def mm(p, m=None):
    p = p.copy()
    if m:
        p.transformBy(m)
    return [round(p.x * CM_TO_MM, 3), round(p.y * CM_TO_MM, 3), round(p.z * CM_TO_MM, 3)]


def strokes(evaluator, m):
    ok, p0, p1 = evaluator.getParameterExtents()
    if not ok:
        return []
    ok, pts = evaluator.getStrokes(p0, p1, STROKE_TOL_CM)
    return [mm(p, m) for p in pts] if ok else []


def bbox_center(bb, m):
    c = adsk.core.Point3D.create((bb.minPoint.x + bb.maxPoint.x) / 2,
                                 (bb.minPoint.y + bb.maxPoint.y) / 2,
                                 (bb.minPoint.z + bb.maxPoint.z) / 2)
    return mm(c, m)


def appearance_color(body):
    try:
        ap = body.appearance
        if ap:
            for prop in ap.appearanceProperties:
                cp = adsk.core.ColorProperty.cast(prop)
                if cp and cp.value:
                    v = cp.value
                    return [round(v.red / 255, 3), round(v.green / 255, 3), round(v.blue / 255, 3)]
    except Exception:
        pass
    return [0.7, 0.7, 0.7]


def body_mesh(native_body, color_body, name, m):
    calc = native_body.meshManager.createMeshCalculator()
    calc.setQuality(adsk.fusion.TriangleMeshQualityOptions.LowQualityTriangleMesh)
    mesh = calc.calculate()
    coords = mesh.nodeCoordinatesAsFloat
    pos = []
    for i in range(0, len(coords), 3):
        pos += mm(adsk.core.Point3D.create(coords[i], coords[i + 1], coords[i + 2]), m)
    return {"name": name, "color": appearance_color(color_body), "positions": pos, "indices": list(mesh.nodeIndices)}


def contexts(root):
    """(component, occurrence-or-None, world transform, visible) for the root and every occurrence."""
    yield root, None, None, True
    for occ in root.allOccurrences:
        yield occ.component, occ, occ.transform2, occ.isVisible


def collect_export(include_hidden_leds=False):
    app = adsk.core.Application.get()
    design = adsk.fusion.Design.cast(app.activeProduct)
    if not design:
        raise RuntimeError("Open eerst een ontwerp (Design workspace).")
    root = design.rootComponent
    leds, buttons, meshes, warnings = {}, [], [], []

    for comp, occ, m, visible in contexts(root):
        if not visible and not include_hidden_leds:
            continue
        component = occ.fullPathName if occ else ""

        def add_path(name, pts):
            if len(pts) >= 2:
                leds.setdefault(name, {"name": name, "component": component, "paths": []})["paths"].append(pts)

        for sk in comp.sketches:
            n = sk.name
            if not (LED_RE.match(n) or BTN_RE.match(n)):
                continue
            if PIXEL_RE.match(n) or BTN_RE.match(n):
                pts = [p for p in sk.sketchPoints if not p.isReference and p != sk.originPoint]
                if pts:
                    entity = {"name": n, "component": component, "pos": mm(pts[0].worldGeometry, m)}
                    if BTN_RE.match(n):
                        buttons.append(entity)
                    else:
                        leds[n] = entity
                continue
            for curve in sk.sketchCurves:
                if not curve.isConstruction:
                    add_path(n, strokes(curve.worldGeometry.evaluator, m))

        if occ is not None and (PIXEL_RE.match(comp.name) or BTN_RE.match(comp.name)):
            bb = None
            for body in comp.bRepBodies:
                proxy = body.createForAssemblyContext(occ)
                if not proxy.isVisible:
                    continue
                if bb is None:
                    bb = body.boundingBox.copy()
                else:
                    bb.combine(body.boundingBox)
            if bb:
                entity = {"name": comp.name, "component": component, "pos": bbox_center(bb, m)}
                if BTN_RE.match(comp.name):
                    buttons.append(entity)
                else:
                    leds[comp.name] = entity
            if PIXEL_RE.match(comp.name):
                continue

        for body in comp.bRepBodies:
            n = body.name
            proxy = body.createForAssemblyContext(occ) if occ else body
            if PIXEL_RE.match(n) and (proxy.isVisible or include_hidden_leds):
                leds.setdefault(n, {"name": n, "component": component, "visible": proxy.isVisible,
                                     "pos": bbox_center(body.boundingBox, m)})
                continue
            if not visible or not proxy.isVisible:
                continue
            if BTN_RE.match(n):
                buttons.append({"name": n, "component": component, "pos": bbox_center(body.boundingBox, m)})
            match = LED_RE.match(n)
            if match and match[1].isdigit() and not n.startswith("LED_COB_") and n not in leds:
                edges = sorted(body.edges, key=lambda e: e.length, reverse=True)
                if edges:
                    add_path(n, strokes(edges[0].evaluator, m))
                    leds[n]["path_source"] = "longest_edge"
                    warnings.append(f"{n}: geen benoemd pad; langste rand is slechts een benadering")
            if not body.faces.count:
                warnings.append(f"{component}/{n}: hulplijn zonder vlakken, niet als mesh getekend")
                continue
            mesh = body_mesh(body, proxy, n, m)
            mesh["component"] = component
            if n.startswith("LED_COB_"):
                mesh["emissive"] = [0.8, 0.3, 0.04]
            meshes.append(mesh)

    up = "z" if app.preferences.generalPreferences.defaultModelingOrientation == \
        adsk.core.DefaultModelingOrientations.ZUpModelingOrientation else "y"
    return {"units": "mm", "up": up, "source": app.activeDocument.name,
            "leds": list(leds.values()), "buttons": buttons, "meshes": meshes, "warnings": warnings}


def run(context):
    ui = adsk.core.Application.get().userInterface
    try:
        data = collect_export(include_hidden_leds=True)
        doc_name = re.sub(r"[^A-Za-z0-9_.-]+", "_", data["source"]).strip("_") or "design"
        out_dir = os.path.normpath(os.path.join(os.path.dirname(__file__), "..", "..", "scenes", doc_name))
        os.makedirs(out_dir, exist_ok=True)
        out = os.path.join(out_dir, "fusion_export.json")
        with open(out, "w") as f:
            json.dump(data, f, separators=(",", ":"))

        n_paths = sum(1 for led in data["leds"] if "paths" in led)
        n_px = sum(1 for led in data["leds"] if "pos" in led)
        msg = (f"Geëxporteerd naar:\n{out}\n\n{n_paths} strip(delen), {n_px} pixels, "
               f"{len(data['buttons'])} knoppen, {len(data['meshes'])} onderdelen.\n\n"
               f"Volgende stap:\npython3 sim/tools/drlove_scene.py build sim/scenes/{doc_name}")
        if data["warnings"]:
            msg += "\n\nLet op:\n" + "\n".join(data["warnings"][:15])
        ui.messageBox(msg)
    except Exception:
        ui.messageBox("Export mislukt:\n{}".format(traceback.format_exc()))
