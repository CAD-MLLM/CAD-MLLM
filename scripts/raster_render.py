"""Render Omni-CAD STEP solids or PLY meshes on the CPU, without a display.

Use the same --src, --idx, --num and --outputs options as occ_render.py.
Each input produces eight 640 x 480 PNGs by default. Use a separate output
directory for comparisons with the original images.
"""

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

import numpy as np
from PIL import Image
import trimesh


def load_mesh(source, temp):
    if source.suffix.lower() == ".ply":
        mesh = trimesh.load(str(source), force="mesh")
    else:
        from OCC.Core.Bnd import Bnd_Box
        from OCC.Core.BRepBndLib import brepbndlib
        from OCC.Extend.DataExchange import read_step_file, write_stl_file

        shape = read_step_file(str(source))
        bounds = Bnd_Box()
        brepbndlib.Add(shape, bounds)
        # Scale the tessellation tolerance with the part, including normalized STEP.
        tolerance = max(1e-6, bounds.SquareExtent() ** 0.5 * 1e-5)
        stl = temp / "part.stl"
        write_stl_file(shape, str(stl), mode="binary",
                       linear_deflection=tolerance, angular_deflection=0.043)
        mesh = trimesh.load(str(stl))
        stl.unlink()

    if not isinstance(mesh, trimesh.Trimesh) or not len(mesh.faces):
        raise ValueError(f"Expected a triangle mesh: {source}")
    if not np.isfinite(mesh.vertices).all() or mesh.extents.max() <= 0:
        raise ValueError(f"Invalid mesh bounds: {source}")
    return mesh


def render(source, out, temp, views):
    mesh = load_mesh(source, temp)
    # The worker reads one indexed mesh and writes consecutive RGB frames.
    vertices = np.asarray(mesh.vertices, dtype=np.float32)
    faces = np.asarray(mesh.faces, dtype=np.int32)
    counts = np.array([len(vertices), len(faces)], dtype=np.int32)
    frames = subprocess.run(
        [str(temp / "raster"), *map(str, views)],
        input=counts.tobytes() + vertices.tobytes() + faces.tobytes(),
        stdout=subprocess.PIPE, check=True,
    ).stdout
    stride = 640 * 480 * 3
    if len(frames) != len(views) * stride:
        raise RuntimeError(f"Incomplete render: {source}")
    for i, view in enumerate(views):
        pixels = frames[i * stride:(i + 1) * stride]
        image = Image.frombytes("RGB", (640, 480), pixels)
        image.save(out / f"{source.stem}_{view:03d}.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--src", type=Path, required=True, help="STEP or PLY folder")
    parser.add_argument("--idx", type=int, default=0, help="first file in sorted order")
    parser.add_argument("--num", type=int, default=10, help="number of parts, -1 for all")
    parser.add_argument("-o", "--outputs", type=Path, help="default: <src>_img")
    parser.add_argument("--views", type=int, nargs="+", choices=range(8),
                        default=list(range(8)), help="view indices, default: all eight")
    args = parser.parse_args()
    if args.idx < 0 or args.num < -1:
        parser.error("use --idx >= 0 and --num >= 0 or -1")
    sources = sorted(p for p in args.src.rglob("*")
                     if p.suffix.lower() in {".step", ".stp", ".ply"} and p.is_file())
    sources = sources[args.idx:None if args.num == -1 else args.idx + args.num]
    if not sources:
        parser.error("no STEP or PLY meshes selected")
    if len({p.stem for p in sources}) != len(sources):
        parser.error("duplicate part names: select a single source format or folder")
    out = args.outputs or Path(str(args.src.absolute()) + "_img")
    out.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", ""))
    if not compiler or not shutil.which(compiler[0]):
        compiler = ["c++"]
    if not shutil.which(compiler[0]):
        parser.error("install a C++17 compiler or set CXX")
    with tempfile.TemporaryDirectory() as directory:
        temp = Path(directory)
        cpp = Path(__file__).with_name("raster.cpp")
        subprocess.run([*compiler, "-std=c++17", "-O3", str(cpp), "-o", str(temp / "raster")],
                       check=True)
        for source in sources:
            if any((out / f"{source.stem}_{v:03d}.png").exists() for v in args.views):
                parser.error(f"images for {source.stem} exist, choose a different --outputs folder")
            print(source, flush=True)
            render(source, out, temp, args.views)


if __name__ == "__main__":
    main()
