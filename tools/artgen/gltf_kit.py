"""High-detail procedural rigged glTF 2.0 (.glb) builder with:
  - 4-bone linear-blend skinning weights per vertex
  - UV coordinates + embedded baseColor & metallicRoughness PNG textures
  - Rich smooth/bevelled/swept geometry primitives with transform stack
  - Software textured + specular preview renderer and true LBS animation posing
"""
from __future__ import annotations

import io
import json
import math
import struct
from contextlib import contextmanager
from pathlib import Path

import numpy as np
from PIL import Image

# ---------------------------------------------------------------------------
# Math helpers (row-vector-free: points are column vectors p' = M @ p)
# ---------------------------------------------------------------------------


def quat_axis_angle(axis, angle):
    axis = np.asarray(axis, dtype=np.float64)
    n = np.linalg.norm(axis)
    if n < 1e-12 or abs(angle) < 1e-12:
        return np.array([0.0, 0.0, 0.0, 1.0])
    axis = axis / n
    s = math.sin(angle * 0.5)
    return np.array([axis[0] * s, axis[1] * s, axis[2] * s, math.cos(angle * 0.5)])


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    ], dtype=np.float64)


def quat_from_euler(rx=0.0, ry=0.0, rz=0.0):
    qx = quat_axis_angle([1, 0, 0], rx)
    qy = quat_axis_angle([0, 1, 0], ry)
    qz = quat_axis_angle([0, 0, 1], rz)
    return quat_mul(qy, quat_mul(qx, qz))


def quat_slerp(q0, q1, t):
    q0 = np.asarray(q0, float)
    q1 = np.asarray(q1, float)
    dot = float(np.dot(q0, q1))
    if dot < 0.0:
        q1 = -q1
        dot = -dot
    if dot > 0.9995:
        res = q0 + t * (q1 - q0)
        return res / np.linalg.norm(res)
    theta_0 = math.acos(min(1.0, dot))
    theta = theta_0 * t
    q2 = q1 - q0 * dot
    q2 = q2 / np.linalg.norm(q2)
    return q0 * math.cos(theta) + q2 * math.sin(theta)


def quat_to_mat(q):
    x, y, z, w = q
    return np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ], dtype=np.float64)


def trs_matrix(t, q=(0, 0, 0, 1), s=(1.0, 1.0, 1.0)):
    m = np.eye(4, dtype=np.float64)
    m[:3, :3] = quat_to_mat(q) * np.asarray(s, dtype=np.float64)[None, :]
    m[:3, 3] = np.asarray(t, dtype=np.float64)
    return m


def mat_translate(x, y, z):
    return trs_matrix([x, y, z])


def mat_rot_x(a):
    return trs_matrix([0, 0, 0], quat_axis_angle([1, 0, 0], a))


def mat_rot_y(a):
    return trs_matrix([0, 0, 0], quat_axis_angle([0, 1, 0], a))


def mat_rot_z(a):
    return trs_matrix([0, 0, 0], quat_axis_angle([0, 0, 1], a))


def inv_mat(m):
    return np.linalg.inv(m)


def smoothstep(a, b, x):
    t = np.clip((x - a) / max(1e-9, (b - a)), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def hex_rgba(h, alpha=1.0):
    h = h.lstrip("#")
    return np.array([int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)] + [alpha], dtype=np.float32)


def shade(col, factor):
    c = np.array(col, dtype=np.float32).copy()
    c[:3] = np.clip(c[:3] * factor, 0.0, 1.0)
    return c


def mix_col(a, b, t):
    a, b = np.asarray(a, np.float32), np.asarray(b, np.float32)
    return a * (1 - t) + b * t


# ---------------------------------------------------------------------------
# UV Atlas helper
# ---------------------------------------------------------------------------

class UVRegion:
    """Maps local (u,v) in [0,1]^2 into a sub-rectangle [u0,v0,u1,v1] of a texture atlas."""

    def __init__(self, u0, v0, u1, v1):
        self.u0, self.v0, self.u1, self.v1 = u0, v0, u1, v1

    def map(self, u, v):
        # Wrap u>1 (tiled circumference) into [0,1), but keep exact u==1.0 at u1 for box/quad UVs.
        u_arr = np.where(np.asarray(u) > 1.0 + 1e-6, np.mod(u, 1.0), np.clip(u, 0.0, 1.0))
        v_arr = np.clip(v, 0.0, 1.0)
        return (self.u0 + u_arr * (self.u1 - self.u0),
                self.v0 + v_arr * (self.v1 - self.v0))


# ---------------------------------------------------------------------------
# Geometry builder
# ---------------------------------------------------------------------------

def _norm_weights(w):
    """Normalize a weight spec: int bone_idx OR list of (bone_idx, weight)."""
    if isinstance(w, (int, np.integer)):
        return [(int(w), 1.0)]
    out = [(int(b), float(wt)) for b, wt in w if wt > 1e-5]
    if not out:
        return [(0, 1.0)]
    out.sort(key=lambda x: -x[1])
    out = out[:4]
    s = sum(wt for _, wt in out)
    return [(b, wt / s) for b, wt in out]


class Geometry:
    def __init__(self):
        self.pos = []
        self.norm = []
        self.uv = []
        self.col = []
        self.joints = []
        self.weights = []
        self.indices = []
        self._xf = np.eye(4, dtype=np.float64)  # current transform

    def xf_matrix(self):
        return self._xf

    @contextmanager
    def push(self, mat):
        old = self._xf
        self._xf = old @ mat
        try:
            yield self
        finally:
            self._xf = old

    def _apply(self, p):
        p = np.asarray(p, float)
        return self._xf[:3, :3] @ p + self._xf[:3, 3]

    def _apply_dir(self, d):
        d = self._xf[:3, :3] @ np.asarray(d, float)
        n = np.linalg.norm(d)
        return d / n if n > 1e-12 else np.array([0.0, 1.0, 0.0])

    def add_vertex(self, p, n, uv, color, weights):
        idx = len(self.pos)
        self.pos.append(self._apply(p))
        self.norm.append(self._apply_dir(n))
        self.uv.append(uv)
        self.col.append(color)
        nw = _norm_weights(weights)
        j = [0, 0, 0, 0]
        wt = [0.0, 0.0, 0.0, 0.0]
        for k, (b, w) in enumerate(nw):
            j[k] = b
            wt[k] = w
        self.joints.append(j)
        self.weights.append(wt)
        return idx

    def add_tri_idx(self, a, b, c):
        self.indices.extend([a, b, c])

    def add_quad_idx(self, a, b, c, d):
        self.indices.extend([a, b, c, a, c, d])

    def add_triangle(self, a, b, c, color, weights, region=None):
        pa, pb, pc = np.asarray(a, float), np.asarray(b, float), np.asarray(c, float)
        n = np.cross(pb - pa, pc - pa)
        ln = np.linalg.norm(n)
        n = n / ln if ln > 1e-12 else np.array([0.0, 1.0, 0.0])
        # Double-sided thin vane: emit both windings so it renders from either side
        for flip in (False, True):
            w = weights
            ia = self.add_vertex(pa, -n if flip else n, region.map(0.1, 0.1) if region else (0.1, 0.1), color, w)
            ib = self.add_vertex(pb, -n if flip else n, region.map(0.5, 0.9) if region else (0.5, 0.9), color, w)
            ic = self.add_vertex(pc, -n if flip else n, region.map(0.9, 0.2) if region else (0.9, 0.2), color, w)
            if flip:
                self.add_tri_idx(ia, ic, ib)
            else:
                self.add_tri_idx(ia, ib, ic)
        return self

    def add_loft(self, sections, color, weights, region=None, cap_start=True, cap_end=True, uv_scale_y=1.0):
        """Loft through N cross-section rings, each a list of M 3D points (same M per ring).
        Rings are ordered along the sweep direction. Section ring winding should be CCW
        when viewed from the tip back toward the start (so outward normal is to the left of travel? No:
        we auto-verify using outward vector from ring center vs ring normal)."""
        n_r = len(sections)
        m = len(sections[0])
        base = len(self.pos)
        # Precompute ring centers and tangents for smooth normals
        centers = [np.mean(np.asarray(s, float), axis=0) for s in sections]
        tangents = []
        for i in range(n_r):
            a = centers[max(0, i - 1)]
            b = centers[min(n_r - 1, i + 1)]
            t = b - a
            ln = np.linalg.norm(t)
            tangents.append(t / ln if ln > 1e-9 else np.array([0, 1, 0]))
        for ir in range(n_r):
            ring = sections[ir]
            for im in range(m):
                p = np.asarray(ring[im], float)
                # Smooth normal from neighbor ring points and along-ring tangent
                prev_p = np.asarray(ring[(im - 1) % m], float)
                next_p = np.asarray(ring[(im + 1) % m], float)
                along = tangents[ir]
                du = next_p - prev_p
                n = np.cross(du, along)
                # Orient away from center
                if np.dot(n, p - centers[ir]) < 0:
                    n = -n
                nl = np.linalg.norm(n)
                n = n / nl if nl > 1e-9 else (p - centers[ir]) / max(1e-6, np.linalg.norm(p - centers[ir]))
                t_along = ir / max(1, n_r - 1)
                w = weights(t_along, p) if callable(weights) else weights
                tu, tv = region.map(im / m, t_along) if region else (im / m, t_along * uv_scale_y)
                self.add_vertex(p, n, (tu, tv), color, w)
        cols = m
        # Determine orientation once from first quad: ring-im direction du vs along direction
        p0 = np.asarray(sections[0][0], float)
        p1 = np.asarray(sections[0][1 % m], float)
        p_next = np.asarray(sections[1][0], float)
        du0 = p1 - p0
        dv0 = p_next - p0
        c_vec = np.cross(du0, dv0)
        out_test = p0 - centers[0]
        # In quad (i0, i1, i2): i1 is im+1 (du0), i2 is next ring (dv0) -> cross(du0, dv0)
        # If c_vec points inward (dot with out_test < 0), swap winding.
        flip = np.dot(c_vec, out_test) < 0
        for ir in range(n_r - 1):
            for im in range(m):
                jm = (im + 1) % m
                i0 = base + ir * cols + im
                i1 = base + ir * cols + jm
                i2 = base + (ir + 1) * cols + jm
                i3 = base + (ir + 1) * cols + im
                if flip:
                    self.add_quad_idx(i0, i3, i2, i1)
                else:
                    self.add_quad_idx(i0, i1, i2, i3)
        # End caps via fan
        for ir, is_start in ((0, True), (n_r - 1, False)):
            if (is_start and not cap_start) or (not is_start and not cap_end):
                continue
            t_dir = -tangents[0] if is_start else tangents[-1]
            ring = sections[ir]
            w_end = weights(0.0 if is_start else 1.0, centers[ir]) if callable(weights) else weights
            ci = self.add_vertex(centers[ir], t_dir, region.map(0.5, 0.0 if is_start else 1.0) if region else (0.5, 0.5), color, w_end)
            idx_ring = [base + ir * cols + im for im in range(m)]
            # Compute signed area normal of ring
            rn = np.zeros(3)
            for im in range(m):
                a = np.asarray(ring[im], float)
                b = np.asarray(ring[(im + 1) % m], float)
                rn += np.cross(a - centers[ir], b - centers[ir])
            want_pos = np.dot(rn, t_dir) > 0
            for im in range(m):
                jm = (im + 1) % m
                if want_pos:
                    self.add_tri_idx(ci, idx_ring[im], idx_ring[jm])
                else:
                    self.add_tri_idx(ci, idx_ring[jm], idx_ring[im])
        return self

    def add_sword_blade(self, base_center, length, half_width, thickness, color, weights, fuller=True, tip_taper=0.88):
        """Diamond-cross-section double-edged blade with recessed fuller groove along each flat.
        Blade extends along +Y from base_center; sharp edges along +-X, thickness along Z."""
        bc = np.asarray(base_center, float)
        n_len = 22
        # Cross-section loop in XZ: right edge (+X), right flat upper, ridge, fuller..., simpler:
        # Use 8-point cross-section: edgeR, flatR_top, ridgeTop, flatL_top, edgeL, flatL_bot, ridgeBot, flatR_bot
        def section(t):
            # t in [0,1]: length parameter
            if t < tip_taper:
                w = half_width * (1.0 - 0.12 * (t / tip_taper))
            else:
                w = half_width * (0.88 * (1.0 - (t - tip_taper) / (1.0 - tip_taper)) ** 0.85)
            w = max(w, 1e-4)
            th = thickness * (1.0 - 0.35 * t)
            groove = th * (0.62 if fuller and t < 0.78 else 1.0)
            y = bc[1] + t * length
            x0, z0 = bc[0], bc[2]
            # CCW in XZ? Keep explicit order around loop
            return [
                (x0 + w, y, z0),                  # right cutting edge
                (x0 + w * 0.55, y, z0 + groove),  # right fuller outer
                (x0 + w * 0.35, y, z0 + th * 0.65),  # ridge side R
                (x0 - w * 0.35, y, z0 + th * 0.65),
                (x0 - w * 0.55, y, z0 + groove),
                (x0 - w, y, z0),                  # left cutting edge
                (x0 - w * 0.55, y, z0 - groove),
                (x0 - w * 0.35, y, z0 - th * 0.65),
                (x0 + w * 0.35, y, z0 - th * 0.65),
                (x0 + w * 0.55, y, z0 - groove),
            ]
        # Simplify to clean 4-face diamond with fuller strip (10 pts risks concave winding); use classic 8-pt diamond:
        def section8(t):
            if t < tip_taper:
                w = half_width * (1.0 - 0.1 * (t / tip_taper))
            else:
                w = half_width * max(0.008, 0.9 * (1.0 - (t - tip_taper) / (1.0 - tip_taper)))
            th = thickness * (1.0 - 0.4 * t)
            y = bc[1] + t * length
            return [
                (bc[0] + w, y, bc[2]),
                (bc[0] + w * 0.45, y, bc[2] + th),
                (bc[0] - w * 0.45, y, bc[2] + th),
                (bc[0] - w, y, bc[2]),
                (bc[0] - w, y, bc[2]),
                (bc[0] - w * 0.45, y, bc[2] - th),
                (bc[0] + w * 0.45, y, bc[2] - th),
                (bc[0] + w, y, bc[2]),
            ]
        sections = [section8(i / n_len) for i in range(n_len + 1)]
        return self.add_loft(sections, color, weights, region=None, cap_start=True, cap_end=True)

    # --- Core surface primitives -------------------------------------------

    def add_surface(self, fn_p, fn_n, nu, nv, color, weights, region=None, wrap_u=False):
        """Parametric smooth surface over u in [0,1] (nu segments), v in [0,1] (nv segments).
        weights may be a single weight-spec or callable(u, v, pos) -> weight-spec.
        region: UVRegion or None (defaults to [0,1]).
        """
        cols = nu + 1 if not wrap_u else nu  # wrap_u shares seam? Use +1 with mapped wrap uv to keep normals simple
        cols = nu + 1
        base = len(self.pos)
        for iv in range(nv + 1):
            v = iv / nv
            for iu in range(nu + 1):
                u = iu / nu
                p = fn_p(u, v)
                n = fn_n(u, v) if fn_n else None
                w = weights(u, v, p) if callable(weights) else weights
                tu, tv = region.map(u, v) if region else (u, v)
                if n is None:
                    # finite difference normal
                    du = 1e-4
                    dv = 1e-4
                    pu1 = np.asarray(fn_p(min(1.0, u + du), v), float)
                    pu0 = np.asarray(fn_p(max(0.0, u - du), v), float)
                    pv1 = np.asarray(fn_p(u, min(1.0, v + dv)), float)
                    pv0 = np.asarray(fn_p(u, max(0.0, v - dv)), float)
                    n = np.cross(pu1 - pu0, pv1 - pv0)
                    ln = np.linalg.norm(n)
                    n = n / ln if ln > 1e-12 else np.array([0.0, 1.0, 0.0])
                self.add_vertex(p, n, (tu, tv), color, w)
        for iv in range(nv):
            for iu in range(nu):
                i0 = base + iv * cols + iu
                i1 = i0 + 1
                i2 = i0 + cols + 1
                i3 = i0 + cols
                self.add_quad_idx(i0, i1, i2, i3)
        return self

    def add_revolve(self, profile, segs, color, weights, region=None, center=(0, 0, 0),
                    scale_xz=(1.0, 1.0), start_angle=0.0, arc=2 * math.pi, smooth=True,
                    cap_top=False, cap_bottom=False):
        """Revolve (r, y) profile around local Y axis. r=0 allowed at ends (poles).
        Profile winds from bottom (y small) to top (y large) for outward CCW normals.
        """
        cx, cy, cz = center
        sx, sz = scale_xz
        closed_arc = abs(arc - 2 * math.pi) < 1e-4
        n_u = segs if closed_arc else segs
        cols = n_u + 1
        base = len(self.pos)

        # Precompute smooth profile tangents for normals
        pts = [np.array([p[0], p[1]], float) for p in profile]
        tangents = []
        for i in range(len(pts)):
            if i == 0:
                t = pts[1] - pts[0]
            elif i == len(pts) - 1:
                t = pts[-1] - pts[-2]
            else:
                t = pts[i + 1] - pts[i - 1]
            ln = np.linalg.norm(t)
            tangents.append(t / ln if ln > 1e-9 else np.array([0.0, 1.0]))

        for ip, (r, y) in enumerate(profile):
            tr, ty = tangents[ip]
            # Outward normal of revolved profile (dr, dy) rotated: (dy, -dr)
            nr, ny = ty, -tr
            v_coord = ip / max(1, len(profile) - 1)
            for iu in range(n_u + 1):
                u = iu / n_u
                ang = start_angle + u * arc
                ca, sa = math.cos(ang), math.sin(ang)
                p = (cx + r * ca * sx, cy + y, cz + r * sa * sz)
                n = (nr * ca / max(sx, 1e-6), ny, nr * sa / max(sz, 1e-6))
                ln = math.sqrt(n[0] ** 2 + n[1] ** 2 + n[2] ** 2)
                n = (n[0] / ln, n[1] / ln, n[2] / ln)
                w = weights(u, v_coord, p) if callable(weights) else weights
                tu, tv = region.map(u * (2.0 if closed_arc else 1.0), v_coord) if region else (u * 2.0, v_coord)
                self.add_vertex(p, n, (tu, tv), color, w)

        for ip in range(len(profile) - 1):
            for iu in range(n_u):
                i0 = base + ip * cols + iu
                i1 = i0 + 1
                i2 = i0 + cols + 1
                i3 = i0 + cols
                # With u going CCW in XZ (cos, sin) and profile going +Y, (u+, v+) cross gives inward? Check:
                # tangent_u = (-sin, 0, cos), tangent_v = (dr*cos, dy, dr*sin) -> t_u x t_v = (-cos*dy, ..., -sin*dy)
                # so order (i0, i3, i2, i1) puts outward first.
                self.add_quad_idx(i0, i3, i2, i1)

        if cap_top and profile[-1][0] > 1e-5:
            r, y = profile[-1]
            self._cap_disc((cx, cy + y, cz), r, scale_xz, (0, 1, 0), segs, color, weights, region, start_angle, arc)
        if cap_bottom and profile[0][0] > 1e-5:
            r, y = profile[0]
            self._cap_disc((cx, cy + y, cz), r, scale_xz, (0, -1, 0), segs, color, weights, region, start_angle, arc)
        return self

    def _cap_disc(self, center, r, scale_xz, normal, segs, color, weights, region, start_angle, arc):
        cx, cy, cz = center
        sx, sz = scale_xz
        c = np.array(center, float)
        center_v = self.add_vertex(c, normal, region.map(0.5, 0.5) if region else (0.5, 0.5), color, weights)
        ring = []
        for i in range(segs + 1):
            u = i / segs
            ang = start_angle + u * arc
            p = (cx + r * math.cos(ang) * sx, cy, cz + r * math.sin(ang) * sz)
            ring.append(self.add_vertex(p, normal, region.map(0.5 + 0.45 * math.cos(ang), 0.5 + 0.45 * math.sin(ang)) if region else (u, 1), color, weights))
        for i in range(segs):
            # reverse order relative to quad orientation for +Y cap
            if normal[1] > 0:
                self.add_tri_idx(center_v, ring[i + 1], ring[i])
            else:
                self.add_tri_idx(center_v, ring[i], ring[i + 1])
        return self

    def add_tube(self, points, radii, segs, color, weights, region=None, oval=(1.0, 1.0),
                 cap_start=True, cap_end=True, smooth_along=True, up_hint=(0, 0, 1)):
        """Sweep circle along polyline `points` with per-point radius `radii`.
        weights: single spec or callable(t_along, point) -> weight spec.
        Normals are smooth around circumference and (optionally) along path via averaged tangents.
        """
        pts = [np.asarray(p, float) for p in points]
        n_p = len(pts)
        if not isinstance(radii, (list, tuple, np.ndarray)):
            radii = [float(radii)] * n_p
        # Compute parallel-transport frames to prevent twisting
        tangents = []
        for i in range(n_p):
            if i == 0:
                t = pts[1] - pts[0]
            elif i == n_p - 1:
                t = pts[-1] - pts[-2]
            else:
                t = pts[i + 1] - pts[i - 1]
            ln = np.linalg.norm(t)
            tangents.append(t / ln if ln > 1e-9 else np.array([0.0, 1.0, 0.0]))

        u_vec = np.cross(tangents[0], np.asarray(up_hint, float))
        if np.linalg.norm(u_vec) < 1e-5:
            u_vec = np.cross(tangents[0], [1.0, 0, 0])
        u_vec /= np.linalg.norm(u_vec)

        base = len(self.pos)
        cols = segs + 1
        for ip in range(n_p):
            t_vec = tangents[ip]
            # parallel transport u_vec
            proj = u_vec - t_vec * float(np.dot(u_vec, t_vec))
            if np.linalg.norm(proj) > 1e-6:
                u_vec = proj / np.linalg.norm(proj)
            v_vec = np.cross(t_vec, u_vec)
            t_along = ip / max(1, n_p - 1)
            r = radii[ip] if isinstance(radii, (list, tuple, np.ndarray)) else radii
            # slope of radius for normal tilt along path
            if ip == 0:
                dr = (radii[1] - r) / max(1e-5, np.linalg.norm(pts[1] - pts[0]))
            elif ip == n_p - 1:
                dr = (r - radii[-2]) / max(1e-5, np.linalg.norm(pts[-1] - pts[-2]))
            else:
                dr = (radii[ip + 1] - radii[ip - 1]) / max(1e-5, np.linalg.norm(pts[ip + 1] - pts[ip - 1]))

            for iu in range(segs + 1):
                u = iu / segs
                ang = 2 * math.pi * u
                ca, sa = math.cos(ang), math.sin(ang)
                off_dir = ca * u_vec * oval[0] + sa * v_vec * oval[1]
                p = pts[ip] + off_dir * r
                radial = (ca * u_vec / oval[0] + sa * v_vec / oval[1])
                n = radial - t_vec * dr
                n /= np.linalg.norm(n)
                w = weights(t_along, p) if callable(weights) else weights
                tv = t_along * (n_p / 6.0)  # modest texture repeat along length
                tu, ty = region.map(u, (t_along % 1.0)) if region else (u, t_along)
                self.add_vertex(p, n, (tu, ty), color, w)

        for ip in range(n_p - 1):
            for iu in range(segs):
                i0 = base + ip * cols + iu
                i1 = i0 + 1
                i2 = i0 + cols + 1
                i3 = i0 + cols
                self.add_quad_idx(i0, i1, i2, i3)

        # Caps (flat discs)
        for end_i, flip in ((0, True), (n_p - 1, False)):
            r = radii[end_i] if isinstance(radii, (list, tuple, np.ndarray)) else radii
            if r < 1e-5 or (end_i == 0 and not cap_start) or (end_i == n_p - 1 and not cap_end):
                continue
            c = pts[end_i]
            t_vec = tangents[end_i] * (-1 if flip else 1)
            u0 = u_vec - tangents[end_i] * float(np.dot(u_vec, tangents[end_i]))
            u0 /= np.linalg.norm(u0)
            v0 = np.cross(t_vec, u0)
            ci = self.add_vertex(c, t_vec, region.map(0.5, 0.5) if region else (0.5, 0.5), color, weights)
            ring = []
            for iu in range(segs + 1):
                ang = 2 * math.pi * iu / segs
                p = c + (math.cos(ang) * u0 * oval[0] + math.sin(ang) * v0 * oval[1]) * r
                ring.append(self.add_vertex(p, t_vec, region.map(0.5 + 0.45 * math.cos(ang), 0.5 + 0.45 * math.sin(ang)) if region else (iu / segs, 0), color, weights))
            for iu in range(segs):
                if flip:
                    self.add_tri_idx(ci, ring[iu + 1], ring[iu])
                else:
                    self.add_tri_idx(ci, ring[iu], ring[iu + 1])
        return self

    def add_sphere(self, center, radius, color, weights, rings=14, segs=20, scale=(1, 1, 1), region=None, uv_range=None):
        """Smooth UV sphere (ellipsoid)."""
        c = np.asarray(center, float)
        sx, sy, sz = scale
        u0, u1, v0, v1 = (0, 1, 0, 1) if uv_range is None else uv_range
        base = len(self.pos)
        for ir in range(rings + 1):
            v = ir / rings
            th = math.pi * v  # 0 at top (+Y), pi at bottom (-Y)
            for isg in range(segs + 1):
                u = isg / segs
                ph = 2 * math.pi * u
                nx = math.sin(th) * math.cos(ph)
                ny = math.cos(th)
                nz = math.sin(th) * math.sin(ph)
                p = (c[0] + nx * radius * sx, c[1] + ny * radius * sy, c[2] + nz * radius * sz)
                n = np.array([nx / max(sx, 1e-6), ny / max(sy, 1e-6), nz / max(sz, 1e-6)])
                n /= np.linalg.norm(n)
                w = weights(u, v, p) if callable(weights) else weights
                tu, tv = region.map(u0 + u * (u1 - u0), v0 + v * (v1 - v0)) if region else (u, v)
                self.add_vertex(p, n, (tu, tv), color, w)
        cols = segs + 1
        for ir in range(rings):
            for isg in range(segs):
                i0 = base + ir * cols + isg
                i1 = i0 + 1
                i2 = i0 + cols + 1
                i3 = i0 + cols
                self.add_quad_idx(i0, i3, i2, i1) if False else self.add_quad_idx(i0, i1, i2, i3)
        return self

    def add_rounded_box(self, center, size, radius, color, weights, region=None, bevel_segs=3, top_color=None):
        """Bevelled box using clamped-normal cube projection so faces stay flat and corners round."""
        cx, cy, cz = center
        sx, sy, sz = [s * 0.5 for s in size]
        r = min(radius, sx * 0.95, sy * 0.95, sz * 0.95)
        # Build 6 rounded faces via sphere-normal projection onto inner box + r
        inner = np.array([max(0.0, sx - r), max(0.0, sy - r), max(0.0, sz - r)])
        half = np.array([sx, sy, sz])

        def emit_face(axis, sign, col):
            base = len(self.pos)
            n_seg = bevel_segs * 2
            for j in range(n_seg + 1):
                for i in range(n_seg + 1):
                    # grid coordinate on [-half, half]
                    u = i / n_seg * 2 - 1
                    v = j / n_seg * 2 - 1
                    q = np.zeros(3)
                    other = [a for a in range(3) if a != axis]
                    q[axis] = sign * half[axis]
                    q[other[0]] = u * half[other[0]]
                    q[other[1]] = v * half[other[1]]
                    qc = np.clip(q, -inner, inner)
                    d = q - qc
                    dl = np.linalg.norm(d)
                    n = d / dl if dl > 1e-9 else np.array([0, 0, 1.0])
                    p = qc + n * r + np.array([cx, cy, cz])
                    w = weights(i / n_seg, j / n_seg, p) if isinstance(weights, UVWeightFn) else weights
                    uv = region.map(i / n_seg, j / n_seg) if region else (i / n_seg, j / n_seg)
                    self.add_vertex(p, n, uv, col, w)
            cols = n_seg + 1
            for j in range(n_seg):
                for i in range(n_seg):
                    i0 = base + j * cols + i
                    i1, i2, i3 = i0 + 1, i0 + cols + 1, i0 + cols
                    # Orient outward: compute two candidate orders via cross product at center
                    pa, pb, pc = [np.array(self.pos[k]) for k in (i0, i1, i2)]
                    nc = np.cross(pb - pa, pc - pa)
                    outward = np.zeros(3)
                    outward[axis] = sign
                    if np.dot(nc, outward) >= 0:
                        self.add_quad_idx(i0, i1, i2, i3)
                    else:
                        self.add_quad_idx(i0, i3, i2, i1)
        # Use uv-weight marker wrapper if callable takes (u,v,p); our public convention for boxes: weights(center_pos)
        emit_face(2, 1, color)
        emit_face(2, -1, color)
        emit_face(0, -1, shade(color, 0.94))
        emit_face(0, 1, shade(color, 0.97))
        emit_face(1, 1, top_color or shade(color, 1.06))
        emit_face(1, -1, shade(color, 0.78))
        return self

    def add_torus(self, center, R, r, axis_dir, color, weights, segs_R=24, segs_r=10, arc=2 * math.pi, region=None):
        """Torus with major radius R around `axis_dir` and tube radius r."""
        c = np.asarray(center, float)
        ax = np.asarray(axis_dir, float)
        ax /= np.linalg.norm(ax)
        ref = np.array([0, 1, 0]) if abs(ax[1]) < 0.9 else np.array([1, 0, 0])
        u0 = np.cross(ax, ref)
        u0 /= np.linalg.norm(u0)
        v0 = np.cross(ax, u0)
        base = len(self.pos)
        cols = segs_r + 1
        closed = abs(arc - 2 * math.pi) < 1e-4
        rings = segs_R + 1
        for iR in range(rings):
            u = iR / segs_R
            a = u * arc
            rad = math.cos(a) * u0 + math.sin(a) * v0
            for ir in range(segs_r + 1):
                v = ir / segs_r
                b = v * 2 * math.pi
                n = rad * math.cos(b) + ax * math.sin(b)
                p = c + rad * R + n * r
                w = weights(u, v, p) if callable(weights) and _is_uv_weight(weights) else weights
                tu, tv = region.map(u * 2, v) if region else (u * 2, v)
                self.add_vertex(p, n, (tu, tv), color, w)
        for iR in range(segs_R):
            for ir in range(segs_r):
                i0 = base + iR * cols + ir
                i1, i2, i3 = i0 + 1, i0 + cols + 1, i0 + cols
                self.add_quad_idx(i0, i1, i2, i3)
        return self

    def add_extruded(self, outline_2d, z_half, bevel, color, weights, region=None, transform=None):
        """Extrude 2D outline (list of (x,y) CCW) along Z from -z_half to +z_half with bevelled front/back edges.
        Optional transform applied on top of current stack."""
        with self.push(transform if transform is not None else np.eye(4)):
            pts = [np.array(p, float) for p in outline_2d]
            # centroid for bevel inset direction approximation
            cen = np.mean(pts, axis=0)
            inset_pts = []
            for p in pts:
                # inset toward centroid by bevel distance (approx)
                d = cen - p
                ln = np.linalg.norm(d)
                inset_pts.append(p + d / max(ln, 1e-6) * min(bevel, ln * 0.3))

            # Caps and bevelled side walls
            back_c = self.add_vertex((cen[0], cen[1], -z_half), (0, 0, -1),
                                     region.map(0.5, 0.5) if region else (0.5, 0.5), color, weights)
            fc_idx = self.add_vertex((cen[0], cen[1], z_half), (0, 0, 1),
                                     region.map(0.5, 1.0) if region else (0.5, 1.0), color, weights)
            back_ring, front_ring, back_bevel, front_bevel = [], [], [], []
            n = len(pts)
            for i, p in enumerate(pts):
                ip = inset_pts[i]
                e_prev = p - pts[i - 1]
                n2d = np.array([e_prev[1], -e_prev[0]])
                n2d /= max(1e-9, np.linalg.norm(n2d))
                if np.dot(n2d, p - cen) < 0:
                    n2d = -n2d
                nb = (n2d[0] * 0.7, n2d[1] * 0.7, -0.7)
                nf = (n2d[0] * 0.7, n2d[1] * 0.7, 0.7)
                back_ring.append(self.add_vertex((ip[0], ip[1], -z_half), (0, 0, -1), (i / n, 0), color, weights))
                front_ring.append(self.add_vertex((ip[0], ip[1], z_half), (0, 0, 1), (i / n, 1), color, weights))
                back_bevel.append(self.add_vertex((p[0], p[1], -z_half + bevel), nb, (i / n, 0.15), shade(color, 0.9), weights))
                front_bevel.append(self.add_vertex((p[0], p[1], z_half - bevel), nf, (i / n, 0.85), shade(color, 1.08), weights))

            for i in range(n):
                j = (i + 1) % n
                self.add_tri_idx(back_c, back_ring[j], back_ring[i])
                self.add_tri_idx(fc_idx, front_ring[i], front_ring[j])
                self.add_quad_idx(back_ring[i], back_ring[j], back_bevel[j], back_bevel[i])
                self.add_quad_idx(back_bevel[i], back_bevel[j], front_bevel[j], front_bevel[i])
                self.add_quad_idx(front_bevel[i], front_bevel[j], front_ring[j], front_ring[i])
        return self


def _is_uv_weight(w):
    try:
        return getattr(w, "_uv_mode", False) is True
    except Exception:
        return False


class UVWeightFn:
    """Wraps callable(u, v, p) so add_rounded_box knows it expects (u,v,p) rather than (p)."""
    _uv_mode = True

    def __init__(self, fn):
        self.fn = fn

    def __call__(self, u, v, p):
        return self.fn(u, v, p)


# ---------------------------------------------------------------------------
# RiggedModel: skeleton + skinned mesh + clips -> GLB with embedded textures
# ---------------------------------------------------------------------------

class RiggedModel:
    def __init__(self, name: str):
        self.name = name
        self.joint_names = []
        self.parents = []
        self.local_t = []
        self.rest_t = []
        self.geo = Geometry()
        self.clips = {}
        self.albedo_pil = None
        self.mr_pil = None
        self.alpha_cutoff = None  # set for foliage alpha masks

    def add_joint(self, name, world_pos, parent=None):
        idx = len(self.joint_names)
        self.joint_names.append(name)
        self.parents.append(parent if parent is not None else -1)
        wp = np.asarray(world_pos, dtype=np.float64)
        self.rest_t.append(wp)
        self.local_t.append(wp - np.asarray(self.rest_t[parent], float) if parent is not None else wp)
        return idx

    def j(self, name):
        return self.joint_names.index(name)

    def rest_world_matrix(self, joint_idx):
        if self.parents[joint_idx] < 0:
            return trs_matrix(self.local_t[joint_idx])
        return self.rest_world_matrix(self.parents[joint_idx]) @ trs_matrix(self.local_t[joint_idx])

    def joint_frame(self, joint_name):
        """World transform of a joint in bind pose (use inside geometry context to model hand-held items)."""
        return self.rest_world_matrix(self.j(joint_name))

    def add_clip(self, name, duration, fps, pose_fn):
        """pose_fn(t_sec) -> dict of joint_name -> (rx, ry, rz) Euler radians (X->Y->Z intrinsic? Y*X*Z order).
        Optional special keys: '__root_offset__': (dx,dy,dz), or any joint '__t__<JointName>' for local translation offset.
        Also accepts tuple (rot_map, root_offset) for backward compatibility.
        """
        frames = max(2, int(round(duration * fps)) + 1)
        times = np.linspace(0.0, duration, frames, dtype=np.float32)
        rots = {jn: [] for jn in self.joint_names}
        trans = {jn: [] for jn in self.joint_names}
        for t in times:
            res = pose_fn(float(t))
            if isinstance(res, tuple) and len(res) == 2 and isinstance(res[0], dict):
                rot_map, root_off = res
            else:
                rot_map = res
                root_off = rot_map.pop("__root_offset__", (0.0, 0.0, 0.0)) if isinstance(rot_map, dict) else (0.0, 0.0, 0.0)
            for jn in self.joint_names:
                rx, ry, rz = rot_map.get(jn, (0.0, 0.0, 0.0))
                rots[jn].append(quat_from_euler(rx, ry, rz))
                tr_off = rot_map.get(f"__t__{jn}", (0.0, 0.0, 0.0))
                base = np.asarray(self.local_t[self.j(jn)], dtype=np.float64)
                extra = root_off if self.parents[self.j(jn)] < 0 else (0.0, 0.0, 0.0)
                trans[jn].append(base + np.asarray(tr_off, float) + np.asarray(extra, float))
        # Loop closure for non-death clips; one-shot clips (Jump / Land / Dead) keep their final pose.
        if name not in ("Dead", "Jump", "Land"):
            for jn in self.joint_names:
                rots[jn][-1] = rots[jn][0]
                trans[jn][-1] = trans[jn][0]
        self.clips[name] = {
            "times": times,
            "rot": {k: np.asarray(v, dtype=np.float32) for k, v in rots.items()},
            "trans": {k: np.asarray(v, dtype=np.float32) for k, v in trans.items()},
        }

    def save_glb(self, path: Path, include_anims=True, metallic_factor=1.0, roughness_factor=1.0):
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        bin_blob = bytearray()
        buffer_views = []
        accessors = []

        def push_bytes(data_bytes, target=None):
            while len(bin_blob) % 4:
                bin_blob.append(0)
            offset = len(bin_blob)
            bin_blob.extend(data_bytes)
            view = {"buffer": 0, "byteOffset": offset, "byteLength": len(data_bytes)}
            if target is not None:
                view["target"] = target
            buffer_views.append(view)
            return len(buffer_views) - 1

        def add_accessor(arr, ctype, atype, target=None, minmax=False):
            arr = np.asarray(arr)
            bv = push_bytes(arr.tobytes(), target)
            acc = {"bufferView": bv, "componentType": ctype, "count": int(arr.shape[0]), "type": atype}
            if minmax and arr.size:
                acc["min"] = np.min(arr, axis=0).astype(float).reshape(-1).tolist()
                acc["max"] = np.max(arr, axis=0).astype(float).reshape(-1).tolist()
            accessors.append(acc)
            return len(accessors) - 1

        pos = np.asarray(self.geo.pos, dtype=np.float32)
        norm = np.asarray(self.geo.norm, dtype=np.float32)
        uv = np.asarray(self.geo.uv, dtype=np.float32)
        col = np.asarray(self.geo.col, dtype=np.float32)
        joints = np.asarray(self.geo.joints, dtype=np.uint16)
        weights = np.asarray(self.geo.weights, dtype=np.float32)
        indices = np.asarray(self.geo.indices, dtype=np.uint32)

        acc_pos = add_accessor(pos, 5126, "VEC3", 34962, minmax=True)
        acc_norm = add_accessor(norm, 5126, "VEC3", 34962)
        acc_uv = add_accessor(uv, 5126, "VEC2", 34962)
        acc_col = add_accessor(col, 5126, "VEC4", 34962)
        acc_j = add_accessor(joints, 5123, "VEC4", 34962)
        acc_w = add_accessor(weights, 5126, "VEC4", 34962)
        acc_idx = add_accessor(indices, 5125, "SCALAR", 34963)

        ibms = np.asarray([inv_mat(self.rest_world_matrix(i)).T for i in range(len(self.joint_names))], dtype=np.float32)
        acc_ibm = add_accessor(ibms, 5126, "MAT4")

        # Nodes: 0 = mesh, 1..N = joints
        joint_first = 1
        nodes = [{"name": f"{self.name}_Mesh", "mesh": 0, "skin": 0}]
        for i, jn in enumerate(self.joint_names):
            nodes.append({"name": jn, "translation": [float(x) for x in self.local_t[i]]})
        for i in range(len(self.joint_names)):
            ch = [joint_first + c for c in range(len(self.joint_names)) if self.parents[c] == i]
            if ch:
                nodes[joint_first + i]["children"] = ch
        joint_node_map = {jn: joint_first + i for i, jn in enumerate(self.joint_names)}

        animations = []
        if include_anims:
            for clip_name, clip in self.clips.items():
                t_acc = add_accessor(clip["times"].reshape(-1, 1), 5126, "SCALAR", minmax=True)
                channels, samplers = [], []
                for jn in self.joint_names:
                    r_acc = add_accessor(clip["rot"][jn], 5126, "VEC4")
                    samplers.append({"input": t_acc, "output": r_acc, "interpolation": "LINEAR"})
                    channels.append({"sampler": len(samplers) - 1,
                                     "target": {"node": joint_node_map[jn], "path": "rotation"}})
                    tr_acc = add_accessor(clip["trans"][jn], 5126, "VEC3")
                    samplers.append({"input": t_acc, "output": tr_acc, "interpolation": "LINEAR"})
                    channels.append({"sampler": len(samplers) - 1,
                                     "target": {"node": joint_node_map[jn], "path": "translation"}})
                animations.append({"name": clip_name, "samplers": samplers, "channels": channels})

        images = []
        textures = []
        samplers = [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}]
        mat_pbr = {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
            "metallicFactor": float(metallic_factor if self.mr_pil is not None else 0.05),
            "roughnessFactor": float(roughness_factor if self.mr_pil is not None else 0.85),
        }
        if self.albedo_pil is not None:
            buf = io.BytesIO()
            self.albedo_pil.save(buf, format="PNG", optimize=True)
            bv = push_bytes(buf.getvalue())
            images.append({"bufferView": bv, "mimeType": "image/png", "name": f"{self.name}_BaseColor"})
            textures.append({"sampler": 0, "source": 0})
            mat_pbr["baseColorTexture"] = {"index": 0}
        if self.mr_pil is not None:
            buf = io.BytesIO()
            self.mr_pil.convert("RGB").save(buf, format="PNG", optimize=True)
            bv = push_bytes(buf.getvalue())
            images.append({"bufferView": bv, "mimeType": "image/png", "name": f"{self.name}_MR"})
            textures.append({"sampler": 0, "source": len(images) - 1})
            mat_pbr["metallicRoughnessTexture"] = {"index": 1}

        mat = {
            "name": f"{self.name}_Mat",
            "pbrMetallicRoughness": mat_pbr,
            "doubleSided": False,
        }
        if self.alpha_cutoff is not None:
            mat["alphaMode"] = "MASK"
            mat["alphaCutoff"] = float(self.alpha_cutoff)
            mat["doubleSided"] = True

        root_joints = [joint_first + i for i, p in enumerate(self.parents) if p < 0]
        gltf = {
            "asset": {"version": "2.0", "generator": "WCE HD Procedural ArtGen"},
            "scene": 0,
            "scenes": [{"name": "Scene", "nodes": [0] + root_joints}],
            "nodes": nodes,
            "meshes": [{
                "name": f"{self.name}_Mesh",
                "primitives": [{
                    "attributes": {
                        "POSITION": acc_pos, "NORMAL": acc_norm, "TEXCOORD_0": acc_uv,
                        "COLOR_0": acc_col, "JOINTS_0": acc_j, "WEIGHTS_0": acc_w,
                    },
                    "indices": acc_idx,
                    "material": 0,
                    "mode": 4,
                }],
            }],
            "skins": [{
                "name": f"{self.name}_Skin",
                "inverseBindMatrices": acc_ibm,
                "skeleton": joint_first,
                "joints": [joint_first + i for i in range(len(self.joint_names))],
            }],
            "materials": [mat],
            "buffers": [{"byteLength": len(bin_blob)}],
            "bufferViews": buffer_views,
            "accessors": accessors,
        }
        if images:
            gltf["images"] = images
            gltf["textures"] = textures
            gltf["samplers"] = samplers
        if animations:
            gltf["animations"] = animations

        while len(bin_blob) % 4:
            bin_blob.append(0)
        gltf["buffers"][0]["byteLength"] = len(bin_blob)
        js = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
        while len(js) % 4:
            js += b" "
        total_len = 12 + 8 + len(js) + 8 + len(bin_blob)
        with open(path, "wb") as f:
            f.write(struct.pack("<III", 0x46546C67, 2, total_len))
            f.write(struct.pack("<II", len(js), 0x4E4F534A))
            f.write(js)
            f.write(struct.pack("<II", len(bin_blob), 0x004E4942))
            f.write(bin_blob)
        return path


# ---------------------------------------------------------------------------
# GLB Loader with true Linear Blend Skinning + texture decode
# ---------------------------------------------------------------------------

class LoadedGLB:
    def __init__(self, path: Path):
        raw = Path(path).read_bytes()
        magic, ver, length = struct.unpack_from("<III", raw, 0)
        assert magic == 0x46546C67 and ver == 2 and length == len(raw)
        jlen, jtype = struct.unpack_from("<II", raw, 12)
        self.gltf = json.loads(raw[20:20 + jlen].decode("utf-8"))
        boff = 20 + jlen
        blen, btype = struct.unpack_from("<II", raw, boff)
        self.binc = raw[boff + 8:boff + 8 + blen]
        g = self.gltf
        prim = g["meshes"][0]["primitives"][0]
        a = prim["attributes"]
        self.pos0 = self.read_acc(a["POSITION"]).copy()
        self.norm0 = self.read_acc(a["NORMAL"]).copy()
        self.uv = self.read_acc(a["TEXCOORD_0"]).copy() if "TEXCOORD_0" in a else np.zeros((len(self.pos0), 2))
        self.col = self.read_acc(a["COLOR_0"]).copy() if "COLOR_0" in a else np.ones((len(self.pos0), 4))
        self.jts = self.read_acc(a["JOINTS_0"]).astype(int)
        self.wts = self.read_acc(a["WEIGHTS_0"]).copy()
        self.idx = self.read_acc(prim["indices"]).astype(int)

        skin = g["skins"][0]
        self.skin_nodes = skin["joints"]
        ibm_arr = self.read_acc(skin["inverseBindMatrices"])  # (N,16) row-major from glTF col-major -> reshape then transpose
        self.ibms = ibm_arr.reshape(-1, 4, 4).transpose(0, 2, 1).copy()

        # Decode baseColor texture if present
        self.albedo_np = None
        mat = g["materials"][prim.get("material", 0)]
        bct = mat["pbrMetallicRoughness"].get("baseColorTexture")
        if bct is not None:
            src = g["textures"][bct["index"]]["source"]
            img_info = g["images"][src]
            bv = g["bufferViews"][img_info["bufferView"]]
            off = bv.get("byteOffset", 0)
            data = self.binc[off:off + bv["byteLength"]]
            im = Image.open(io.BytesIO(data)).convert("RGBA")
            self.albedo_np = np.asarray(im, dtype=np.float32) / 255.0

        mr_tex = mat["pbrMetallicRoughness"].get("metallicRoughnessTexture")
        self.mr_np = None
        if mr_tex is not None:
            src = g["textures"][mr_tex["index"]]["source"]
            bv = g["bufferViews"][g["images"][src]["bufferView"]]
            off = bv.get("byteOffset", 0)
            im = Image.open(io.BytesIO(self.binc[off:off + bv["byteLength"]])).convert("RGB")
            self.mr_np = np.asarray(im, dtype=np.float32) / 255.0

    def read_acc(self, idx):
        acc = self.gltf["accessors"][idx]
        bv = self.gltf["bufferViews"][acc["bufferView"]]
        off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
        ncomp = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[acc["type"]]
        dt = {5126: np.float32, 5123: np.uint16, 5125: np.uint32}[acc["componentType"]]
        stride = bv.get("byteStride", ncomp * np.dtype(dt).itemsize)
        if stride == ncomp * np.dtype(dt).itemsize:
            arr = np.frombuffer(self.binc, dtype=dt, count=acc["count"] * ncomp, offset=off)
            return arr.reshape(acc["count"], ncomp).astype(np.float64)
        out = np.zeros((acc["count"], ncomp), float)
        step = np.dtype(dt).itemsize
        for i in range(acc["count"]):
            out[i] = np.frombuffer(self.binc, dtype=dt, count=ncomp, offset=off + i * stride)
        return out

    def pose(self, clip_name="Idle", time_sec=0.0, override_rot=None):
        """override_rot: optional dict {node_name: (rx,ry,rz) Euler radians} applied after clip sampling."""
        g = self.gltf
        nodes = g["nodes"]
        n_nodes = len(nodes)
        loc_t = {i: np.array(nodes[i].get("translation", [0, 0, 0]), float) for i in range(n_nodes)}
        loc_q = {i: np.array(nodes[i].get("rotation", [0, 0, 0, 1]), float) for i in range(n_nodes)}
        loc_s = {i: np.array(nodes[i].get("scale", [1, 1, 1]), float) for i in range(n_nodes)}
        parent = {}
        for i, nd in enumerate(nodes):
            for ch in nd.get("children", []):
                parent[ch] = i

        if clip_name and "animations" in g:
            anim = next((a for a in g["animations"] if a["name"] == clip_name), None)
            if anim:
                dur = max(g["accessors"][s["input"]]["max"][0] for s in anim["samplers"])
                t = min(max(0.0, time_sec), dur)
                for ch in anim["channels"]:
                    s = anim["samplers"][ch["sampler"]]
                    ta = self.read_acc(s["input"])[:, 0]
                    va = self.read_acc(s["output"])
                    ni = ch["target"]["node"]
                    if t <= ta[0]:
                        val = va[0]
                    elif t >= ta[-1]:
                        val = va[-1]
                    else:
                        k = int(np.searchsorted(ta, t)) - 1
                        k = max(0, min(k, len(ta) - 2))
                        u = (t - ta[k]) / max(1e-8, ta[k + 1] - ta[k])
                        val = va[k] * (1 - u) + va[k + 1] * u
                        if ch["target"]["path"] == "rotation":
                            val /= np.linalg.norm(val)
                    path = ch["target"]["path"]
                    if path == "rotation":
                        loc_q[ni] = val
                    elif path == "translation":
                        loc_t[ni] = val
                    elif path == "scale":
                        loc_s[ni] = val

        glob = {}

        if override_rot:
            for i, nd in enumerate(nodes):
                nm = nd.get("name")
                if nm in override_rot:
                    loc_q[i] = quat_from_euler(*override_rot[nm])

        def get_glob(i):
            if i in glob:
                return glob[i]
            m = trs_matrix(loc_t[i], loc_q[i], loc_s[i])
            if i in parent:
                m = get_glob(parent[i]) @ m
            glob[i] = m
            return m

        skin_mats = [get_glob(ni) @ self.ibms[i] for i, ni in enumerate(self.skin_nodes)]
        pos = np.zeros_like(self.pos0)
        nrm = np.zeros_like(self.norm0)
        for k in range(4):
            w = self.wts[:, k]
            mask = w > 1e-6
            if not mask.any():
                continue
            # Group by joint index for vectorized transform
            for ji in np.unique(self.jts[mask, k]):
                sel = mask & (self.jts[:, k] == ji)
                sm = skin_mats[int(ji)]
                vh = pos[sel]  # accumulate linear combo of transformed homogeneous coords
                src_p = self.pos0[sel]
                tp = src_p @ sm[:3, :3].T + sm[:3, 3][None, :]
                pos[sel] += tp * w[sel, None]
                tn = self.norm0[sel] @ sm[:3, :3].T
                tn /= np.maximum(1e-9, np.linalg.norm(tn, axis=1, keepdims=True))
                nrm[sel] += tn * w[sel, None]
        nrm /= np.maximum(1e-9, np.linalg.norm(nrm, axis=1, keepdims=True))
        self._last_glob = glob
        return pos, nrm

    def joint_world_pos(self, joint_name: str, clip_name="Idle", time_sec=0.0, override_rot=None):
        self.pose(clip_name, time_sec, override_rot=override_rot)
        for i, nd in enumerate(self.gltf["nodes"]):
            if nd.get("name") == joint_name:
                return self._last_glob[i][:3, 3].copy()
        raise KeyError(joint_name)


def load_glb_geometry(path: Path, clip_name=None, time_sec=0.0):
    """Backward-compatible helper: returns (posed_pos, col, idx)."""
    m = LoadedGLB(path)
    pos, _ = m.pose(clip_name or "Idle", time_sec)
    return pos, m.col, m.idx


def render_loaded(mesh: LoadedGLB, clip_name="Idle", time_sec=0.0, out_size=512,
                  yaw=0.6, pitch=0.45, zoom=1.0, bg=(26, 32, 42, 255), center_y=None, scale_px=None):
    pos, nrm = mesh.pose(clip_name, time_sec)
    return render_mesh(pos, mesh.col, mesh.idx, out_size=out_size, yaw=yaw, pitch=pitch,
                       zoom=zoom, bg=bg, center_y=center_y, uvs=mesh.uv, tex=mesh.albedo_np,
                       normals=nrm, scale_px=scale_px)


def _get_rasterizer():
    from numba import njit

    @njit(cache=True)
    def rasterize(sx, sy, sz, a_i, b_i, c_i, n_cam, base_rgb, light, rim_l, hv, bg, uvs, tex, has_tex):
        H = bg.shape[0]
        W = bg.shape[1]
        out = bg.copy()
        zbuf = np.full((H, W), -1e18, dtype=np.float64)
        t_h = tex.shape[0]
        t_w = tex.shape[1]
        l1x, l1y, l1z = light[0], light[1], light[2]
        l2x, l2y, l2z = rim_l[0], rim_l[1], rim_l[2]
        hx, hy, hz = hv[0], hv[1], hv[2]
        n_tris = a_i.shape[0]
        for ti in range(n_tris):
            a = a_i[ti]
            b = b_i[ti]
            c = c_i[ti]
            x0, y0, z0 = sx[a], sy[a], sz[a]
            x1, y1, z1 = sx[b], sy[b], sz[b]
            x2, y2, z2 = sx[c], sy[c], sz[c]
            area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
            if area > -1e-6 and area < 1e-6:
                continue
            xmin = int(math.floor(min(x0, min(x1, x2))))
            xmax = int(math.ceil(max(x0, max(x1, x2))))
            ymin = int(math.floor(min(y0, min(y1, y2))))
            ymax = int(math.ceil(max(y0, max(y1, y2))))
            if xmin < 0:
                xmin = 0
            if ymin < 0:
                ymin = 0
            if xmax > W - 1:
                xmax = W - 1
            if ymax > H - 1:
                ymax = H - 1
            inv_area = 1.0 / area
            na0, na1, na2 = n_cam[a, 0], n_cam[a, 1], n_cam[a, 2]
            nb0, nb1, nb2 = n_cam[b, 0], n_cam[b, 1], n_cam[b, 2]
            nc0, nc1, nc2 = n_cam[c, 0], n_cam[c, 1], n_cam[c, 2]
            # Face normal in camera space for backside check
            ux, uy, uz = x1 - x0, y1 - y0, 0.0
            # geometric normal from posed screen z slope
            zn1 = (z1 - z0)
            zn2 = (z2 - z0)
            fx0, fy0, fz0 = ux, -uy, 0.0
            for py in range(ymin, ymax + 1):
                yy = py + 0.5
                for px in range(xmin, xmax + 1):
                    xx = px + 0.5
                    w0 = ((x1 - xx) * (y2 - yy) - (y1 - yy) * (x2 - xx)) * inv_area
                    w1 = ((x2 - xx) * (y0 - yy) - (y2 - yy) * (x0 - xx)) * inv_area
                    w2 = 1.0 - w0 - w1
                    if w0 < -1e-4 or w1 < -1e-4 or w2 < -1e-4:
                        continue
                    zz = w0 * z0 + w1 * z1 + w2 * z2
                    if zz > zbuf[py, px]:
                        zbuf[py, px] = zz
                        nx = na0 * w0 + nb0 * w1 + nc0 * w2
                        ny = na1 * w0 + nb1 * w1 + nc1 * w2
                        nz = na2 * w0 + nb2 * w1 + nc2 * w2
                        nl = math.sqrt(nx * nx + ny * ny + nz * nz)
                        if nl < 1e-8:
                            nl = 1.0
                        nx /= nl
                        ny /= nl
                        nz /= nl
                        # Two-sided lighting: orient normal toward camera (+Z)
                        if nz < 0.0:
                            nx = -nx
                            ny = -ny
                            nz = -nz
                        diff = nx * l1x + ny * l1y + nz * l1z
                        if diff < 0.0:
                            diff = 0.0
                        rim = nx * l2x + ny * l2y + nz * l2z
                        if rim < 0.0:
                            rim = 0.0
                        sh = nx * hx + ny * hy + nz * hz
                        if sh < 0.0:
                            sh = 0.0
                        sh2 = sh * sh
                        spec = sh2 * sh2 * sh2 * sh2 * sh2 * sh2  # ^12
                        if has_tex == 1:
                            u = w0 * uvs[a, 0] + w1 * uvs[b, 0] + w2 * uvs[c, 0]
                            v = w0 * uvs[a, 1] + w1 * uvs[b, 1] + w2 * uvs[c, 1]
                            u = u - math.floor(u)
                            if v < 0.0:
                                v = 0.0
                            elif v > 1.0:
                                v = 1.0
                            tx = int(u * (t_w - 1))
                            ty = int(v * (t_h - 1))
                            r = tex[ty, tx, 0]
                            g = tex[ty, tx, 1]
                            bl = tex[ty, tx, 2]
                        else:
                            r = base_rgb[ti, 0]
                            g = base_rgb[ti, 1]
                            bl = base_rgb[ti, 2]
                        lit = 0.30 + 0.70 * diff + 0.16 * rim
                        ro = r * lit + 0.14 * spec
                        go = g * lit + 0.14 * spec
                        bo = bl * lit + 0.14 * spec
                        out[py, px, 0] = int(min(255.0, max(0.0, ro * 255.0)))
                        out[py, px, 1] = int(min(255.0, max(0.0, go * 255.0)))
                        out[py, px, 2] = int(min(255.0, max(0.0, bo * 255.0)))
                        out[py, px, 3] = 255
        return out

    return rasterize


_RASTERIZER = None


def render_mesh(pos, col, idx, out_size=360, yaw=0.6, pitch=0.55, zoom=1.0, bg=(28, 33, 42, 255),
                center_y=None, uvs=None, tex=None, normals=None, scale_px=None):
    """True Z-buffer per-pixel software rasterizer (Numba JIT) with texture & specular highlights."""
    global _RASTERIZER
    if _RASTERIZER is None:
        _RASTERIZER = _get_rasterizer()

    bg_arr = np.zeros((out_size, out_size, 4), dtype=np.uint8)
    for y in range(out_size):
        f = y / out_size
        bg_arr[y, :] = (int(np.clip(bg[0] * (1.22 - 0.45 * f), 0, 255)),
                        int(np.clip(bg[1] * (1.22 - 0.45 * f), 0, 255)),
                        int(np.clip(bg[2] * (1.22 - 0.45 * f), 0, 255)), 255)

    cy, sy = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    rx = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]])
    rot = rx @ ry

    target_y = float(np.mean(pos[:, 1]) * 0.7) if center_y is None else float(center_y)
    p = (pos - np.array([0, target_y, 0])) @ rot.T
    mn, mx = p.min(axis=0), p.max(axis=0)
    span = max(mx[0] - mn[0], mx[1] - mn[1], 0.5)
    if scale_px is not None:
        scale = float(scale_px)
    else:
        scale = out_size * 0.88 / span * zoom
    cx = (mn[0] + mx[0]) * 0.5 if center_y is None else 0.0
    cyw = (mn[1] + mx[1]) * 0.5 if center_y is None else 0.0
    sx = ((p[:, 0] - cx) * scale + out_size * 0.5).astype(np.float64)
    sy_ = (out_size * 0.5 - (p[:, 1] - cyw) * scale).astype(np.float64)
    sz = p[:, 2].astype(np.float64)

    tris = idx.reshape(-1, 3)
    a_i, b_i, c_i = tris[:, 0].astype(np.int64), tris[:, 1].astype(np.int64), tris[:, 2].astype(np.int64)

    if normals is not None:
        n_cam = np.ascontiguousarray(normals @ rot.T, dtype=np.float64)
    else:
        fa, fb, fc = pos[a_i], pos[b_i], pos[c_i]
        n_face = np.cross(fb - fa, fc - fa)
        n_face /= np.maximum(1e-9, np.linalg.norm(n_face, axis=1, keepdims=True))
        n_cam = np.ascontiguousarray(n_face[a_i] @ rot.T, dtype=np.float64)

    light = np.array([-0.42, 0.78, 0.55], dtype=np.float64)
    light /= np.linalg.norm(light)
    rim_l = np.array([0.65, 0.35, -0.68], dtype=np.float64)
    rim_l /= np.linalg.norm(rim_l)
    hv = light + np.array([0.0, 0.0, 1.0])
    hv /= np.linalg.norm(hv)

    base_rgb = ((col[a_i, :3] + col[b_i, :3] + col[c_i, :3]) / 3.0).astype(np.float64)
    has_tex = 1 if (tex is not None and uvs is not None) else 0
    if tex is None:
        tex = np.zeros((2, 2, 4), dtype=np.float32)
    uv_arr = uvs.astype(np.float64) if uvs is not None else np.zeros((len(pos), 2), dtype=np.float64)
    return _RASTERIZER(sx, sy_, sz, a_i, b_i, c_i, n_cam, base_rgb,
                       light, rim_l, hv, bg_arr, uv_arr, tex.astype(np.float32), has_tex)
