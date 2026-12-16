"""Record the twisting color cube of rerun's `examples/notebook/notebook/cube.ipynb` to an .rrd file."""

from __future__ import annotations

import math
import sys

import numpy as np
import rerun as rr  # pip install rerun-sdk


def build_color_grid(x_count: int, y_count: int, z_count: int, twist: float) -> tuple[np.ndarray, np.ndarray]:
    grid = np.mgrid[
        slice(-x_count, x_count, x_count * 1j),
        slice(-y_count, y_count, y_count * 1j),
        slice(-z_count, z_count, z_count * 1j),
    ]
    angle = np.linspace(-float(twist) / 2, float(twist) / 2, z_count)
    for z in range(z_count):
        xv, yv, zv = grid[:, :, :, z]
        rot_xv = xv * math.cos(angle[z]) - yv * math.sin(angle[z])
        rot_yv = xv * math.sin(angle[z]) + yv * math.cos(angle[z])
        grid[:, :, :, z] = [rot_xv, rot_yv, zv]
    positions = np.vstack([xyz.ravel() for xyz in grid])
    colors = np.vstack([
        xyz.ravel()
        for xyz in np.mgrid[
            slice(0, 255, x_count * 1j),
            slice(0, 255, y_count * 1j),
            slice(0, 255, z_count * 1j),
        ]
    ])
    return positions.T, colors.T.astype(np.uint8)


rr.init("rerun_example_cube")
rr.save(sys.argv[1])

STEPS = 100
twists = math.pi * np.sin(np.linspace(0, math.tau, STEPS)) / 4
for t in range(STEPS):
    rr.set_time("step", sequence=t)
    positions, colors = build_color_grid(10, 10, 10, twist=twists[t])
    rr.log("cube", rr.Points3D(positions, colors=colors, radii=0.5))
