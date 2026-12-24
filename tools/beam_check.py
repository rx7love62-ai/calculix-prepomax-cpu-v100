"""Check the installed PrePoMax model, meshing, solver and result reader through its Python API."""
import json
import math
import sys
from pathlib import Path
from time import perf_counter

# The bundled straight beam is 200 x 20 x 10 mm. A Poisson ratio of zero
# makes a uniform uniaxial pressure an exact solution even at the clamped end.
mesh_choice = sys.argv[1]
root = Path(pmx.work_directory)
part = pmx.model.geometry.parts.first()
selection = pmx.create.selection_by_ids("geometry", "geometry", "parts", [part.id])
pmx.model.mesh.setup_items.add_meshing_parameters("Sizes", selection, max_size=5.0)
if mesh_choice == "tet":
    pmx.model.mesh.setup_items.add_netgen_mesh("Netgen", selection)
elif mesh_choice != "auto":
    raise ValueError(mesh_choice)
start = perf_counter()
mesh_status = dict(pmx.model.mesh.generate(part.name))
mesh_seconds = perf_counter() - start
if not mesh_status or any(mesh_status.values()):
    raise RuntimeError(str(mesh_status))


mesh_part = pmx.model.parts.first()
mesh = pmx.model
nn = int(mesh.nodes.count)
ne = int(mesh.elements.count)
element_types = dict(pmx.model.parts.get_element_types(mesh_part.name))
if not nn or not ne:
    raise ValueError("empty mesh")
faces = mesh_part.get_face_data()
lo = min(range(faces.count), key=lambda i: faces.centroids[i][0])
hi = max(range(faces.count), key=lambda i: faces.centroids[i][0])
if abs(faces.centroids[lo][0]) > 1e-5 or abs(faces.centroids[hi][0]-200.0) > 1e-5:
    raise ValueError("unexpected beam end faces")
end_ids = [int(faces.ids[lo]), int(faces.ids[hi])]
fixed = pmx.create.selection_by_ids("femodel", "nodes", "surfaces", {mesh_part.id:[end_ids[0]]})
pushed = pmx.create.selection_by_ids("femodel", "surfaces", "surfaces", {mesh_part.id:[end_ids[1]]})
all_elements = pmx.create.selection_by_ids("femodel", "parts", "parts", [mesh_part.id])
pmx.model.materials.add("Steel", pmx.create.elastic(210000., 0.0))
pmx.model.sections.add_solid("BeamSection", "Steel", all_elements)
step = pmx.model.steps.add_static("Compression")
step.bcs.add_fixed("FixedEnd", fixed)
step.loads.add_pressure("EndPressure", pushed, 42.)
job = pmx.jobs.add("BeamCheck") if "default" in sys.argv[2:] else pmx.jobs.add("BeamCheck", number_of_cpus=2)
status = job.run(wait=True, timeout=100)
(root / "job_output.txt").write_text(str(job.get_output()), encoding="utf-8")
if str(status) != "OK":
    raise RuntimeError(str(status))
pmx.jobs.open_results(job.name)
result = pmx.results.current
increment = result.steps[1].increments[1]
disp = increment.fields["DISP"].get_extremes("U1")
stress = increment.fields["STRESS"].get_extremes("MISES")
observed_displacement = float(disp.min_value)
min_stress = float(stress.min_value)
max_stress = float(stress.max_value)
receipt = {
    "case": mesh_choice, "mesh_seconds": mesh_seconds, "mesh_status": mesh_status,
    "nodes": nn, "elements": ne, "element_types": element_types,
    "end_faces": end_ids, "solver": str(job.executable), "job_cpus": int(job.number_of_cpus), "job_status": str(status),
    "result_nodes": int(result.mesh.nodes.count), "result_elements": int(result.mesh.elements.count),
    "min_U1_mm": observed_displacement, "expected_min_U1_mm": -0.04,
    "min_Mises_MPa": min_stress, "max_Mises_MPa": max_stress, "expected_Mises_MPa": 42.,
}
(root / "readback.json").write_text(json.dumps(receipt, ensure_ascii=False, indent=2), encoding="utf-8")
if not (math.isclose(observed_displacement, -0.04, rel_tol=1e-4, abs_tol=1e-8)
        and math.isclose(min_stress, 42.0, rel_tol=1e-4)
        and math.isclose(max_stress, 42.0, rel_tol=1e-4)):
    raise ValueError(str(receipt))

if "capture" in sys.argv[2:]:
    pmx.view.set_result_field("DISP","U1")
    pmx.view.set_orientation("Isometric")
    pmx.view.zoom_to_fit()
    pmx.view.save_image(str(root/"displacement.png"), False, 1)
