"""engine_settings.py — registry-driven settings (98). `settings.<name>` access is unchanged.
UI panel, console, presets, save/load, GLSL uniforms and the C++ header are all generated from _REG.
Run `python engine_settings.py --cpp > settings_fields.h` to (re)generate the C++ defaults."""
import sys

_REG, _BY = [], {}
CATEGORIES = ["RT", "Light", "Mat", "Sky", "Post", "World", "LOD", "Sys"]


def _add(cat, gl, *rows):
    for r in rows:
        n, d = r[0], r[1]
        if isinstance(d, bool): k, lo, hi, op = "bool", 0, 1, None
        elif len(r) == 3: k, lo, hi, op = "enum", 0, len(r[2]) - 1, list(r[2])
        elif isinstance(d, int): k, lo, hi, op = "int", r[2], r[3], None
        else: k, lo, hi, op = "float", r[2], r[3], None
        m = dict(name=n, default=d, cat=cat, kind=k, lo=lo, hi=hi, opts=op, gl=gl)
        _REG.append(m); _BY[n] = m


TONEMAPS = ["aces", "reinhard", "filmic", "uncharted", "linear"]
VIEWS = ["beauty", "normals", "depth", "ao", "shadow", "bounces", "lod"]

_add("RT", True,
     ("ray_tracing_enabled", True), ("reflection_bounces", 2, 0, 8), ("rt_samples_per_pixel", 2, 1, 16),
     ("rt_russian_roulette", True), ("rt_debug_view", "beauty", VIEWS))
_add("RT", False,
     ("force_fragment_rt_path", False), ("rt_resolution_scale", 1.0, 0.25, 1.0), ("rt_accumulation_enabled", True))
_add("Light", True,
     ("shadow_rays_enabled", True), ("rt_shadow_softness", 0.25, 0.0, 1.0), ("rt_shadow_samples", 2, 1, 16),
     ("rt_ao_enabled", True), ("rt_ao_samples", 3, 1, 16), ("rt_ao_radius", 1.5, 0.1, 6.0), ("rt_ao_strength", 1.0, 0.0, 2.0),
     ("gi_enabled", True), ("rt_gi_strength", 1.0, 0.0, 3.0), ("rt_ambient_intensity", 0.25, 0.0, 2.0))
_add("Mat", True,
     ("rt_reflections_enabled", True), ("rt_reflectivity", 1.0, 0.0, 2.0), ("rt_roughness", 0.0, 0.0, 1.0),
     ("rt_fresnel_enabled", True), ("rt_specular_enabled", True), ("rt_specular_power", 64.0, 2.0, 512.0),
     ("rt_specular_strength", 0.6, 0.0, 4.0), ("rt_ground_enabled", True), ("rt_ground_height", -1.5, -10.0, 10.0),
     ("rt_ground_reflectivity", 0.15, 0.0, 1.0), ("rt_checker_scale", 2.0, 0.5, 16.0))
_add("Sky", True,
     ("rt_sky_gradient", True), ("rt_sun_disc", True), ("rt_sun_size", 1.5, 0.3, 10.0), ("rt_stars", True),
     ("rt_clouds", True), ("rt_cloud_coverage", 0.45, 0.0, 1.0), ("fog_enabled", False), ("fog_density", 0.015, 0.0, 0.2),
     ("fog_height_falloff", 0.1, 0.0, 1.0), ("volumetric_light_enabled", False), ("volumetric_steps", 12, 4, 32),
     ("volumetric_strength", 0.5, 0.0, 2.0))
_add("LOD", True,   # ray-tracer LOD: expensive effects fade out with camera distance
     ("rt_lod_enabled", True), ("rt_lod_shadow_distance", 60.0, 5.0, 500.0), ("rt_lod_ao_distance", 30.0, 5.0, 500.0),
     ("rt_lod_gi_distance", 40.0, 5.0, 500.0), ("rt_lod_reflection_distance", 80.0, 5.0, 500.0))
_add("LOD", False,  # mesh LOD (engine_lod.py)
     ("lod_enabled", True), ("lod_num_tiers", 3, 2, 5), ("lod_distance_tier1", 15.0, 2.0, 50.0),
     ("lod_distance_tier2", 40.0, 10.0, 100.0), ("lod_bias", 0.0, -2.0, 2.0), ("lod_screen_space", False),
     ("lod_hysteresis", 0.1, 0.0, 0.5), ("lod_min_keep_ratio", 0.1, 0.02, 0.5), ("lod_cull_distance", 0.0, 0.0, 1000.0),
     ("lod_frustum_culling", True), ("lod_force_tier", -1, -1, 4), ("lod_debug_coloring", False))
_add("World", True,
     ("procedural_world_enabled", True), ("noise_octaves", 4, 1, 8), ("warp_tunnel_mode", False))
_add("World", False,
     ("day_night_enabled", True), ("time_of_day", 0.3, 0.0, 1.0), ("day_night_speed", 0.01, 0.0, 0.1),
     ("camera_mode", "fly", ["fly", "fps"]), ("vr_stereo_enabled", False), ("fov_degrees", 70.0, 30.0, 120.0),
     ("vr_eye_separation", 0.064, 0.02, 0.15), ("camera_speed", 6.0, 1.0, 50.0))
_add("Post", True,
     ("exposure", 1.0, 0.1, 8.0), ("tonemap_operator", "aces", TONEMAPS), ("gamma", 2.2, 1.0, 3.0),
     ("contrast", 1.0, 0.5, 2.0), ("saturation", 1.0, 0.0, 2.0), ("bloom_enabled", True),
     ("bloom_intensity", 0.25, 0.0, 2.0), ("bloom_threshold", 1.0, 0.0, 4.0), ("vignette_strength", 0.3, 0.0, 1.0),
     ("film_grain_strength", 0.0, 0.0, 0.3), ("sharpen_strength", 0.0, 0.0, 2.0), ("fxaa_enabled", True),
     ("dof_enabled", False), ("dof_focus_distance", 12.0, 0.5, 200.0), ("dof_aperture", 0.4, 0.0, 2.0),
     ("lens_distortion", 0.0, -0.5, 0.5), ("scanline_strength", 0.0, 0.0, 1.0), ("pixel_size", 1, 1, 32),
     ("motion_blur_enabled", True), ("motion_blur_strength", 0.5, 0.0, 1.0),
     ("chromatic_aberration_enabled", True), ("chromatic_aberration_strength", 0.004, 0.0, 0.02),
     ("retro_glitch_enabled", False), ("retro_glitch_strength", 0.3, 0.0, 1.0))
_add("Sys", False,
     ("gravity_scale", 1.0, 0.0, 3.0), ("collision_enabled", True), ("physics_substeps", 1, 1, 8),
     ("accelerator_enabled", True), ("accelerator_attempt_compile", True))

PRESETS = {
    "performance": dict(rt_samples_per_pixel=1, reflection_bounces=1, rt_shadow_samples=1, rt_ao_enabled=False,
                        gi_enabled=False, rt_resolution_scale=0.5, bloom_enabled=False, fxaa_enabled=False,
                        motion_blur_enabled=False, chromatic_aberration_enabled=False, rt_clouds=False),
    "balanced": {},
    "quality": dict(rt_samples_per_pixel=4, reflection_bounces=4, rt_shadow_samples=6, rt_ao_samples=6,
                    rt_shadow_softness=0.4),
    "cinematic": dict(rt_samples_per_pixel=8, reflection_bounces=5, rt_shadow_samples=8, rt_ao_samples=8,
                      dof_enabled=True, vignette_strength=0.5, film_grain_strength=0.05, bloom_intensity=0.4,
                      tonemap_operator="filmic", volumetric_light_enabled=True, fog_enabled=True,
                      chromatic_aberration_strength=0.002),
    "retro": dict(pixel_size=4, scanline_strength=0.5, retro_glitch_enabled=True, chromatic_aberration_strength=0.008,
                  tonemap_operator="linear", rt_ao_enabled=False, fxaa_enabled=False, saturation=1.3),
    "debug_lod": dict(lod_debug_coloring=True, rt_debug_view="lod"),
}


def _coerce(m, v, cur):
    k = m["kind"]
    if k == "bool": return bool(v)
    if k == "enum":
        if isinstance(v, str): return v if v in m["opts"] else cur
        return m["opts"][max(0, min(len(m["opts"]) - 1, int(v)))]
    v = max(m["lo"], min(m["hi"], float(v)))
    return int(round(v)) if k == "int" else v


class EngineSettings:
    def __init__(self):
        object.__setattr__(self, "_version", 0)
        for m in _REG: object.__setattr__(self, m["name"], m["default"])

    def __setattr__(self, k, v):
        m = _BY.get(k)
        if m:
            v = _coerce(m, v, getattr(self, k))
            if v != getattr(self, k): object.__setattr__(self, "_version", self._version + 1)
        object.__setattr__(self, k, v)

    @property
    def version(self): return self._version

    def as_dict(self): return {m["name"]: getattr(self, m["name"]) for m in _REG}

    def gl_values(self):
        out = {}
        for m in _REG:
            if not m["gl"]: continue
            v = getattr(self, m["name"])
            out["u_" + m["name"]] = (m["opts"].index(v) if m["kind"] == "enum"
                                     else float(v) if m["kind"] == "float" else int(v))
        return out

    def set_from_string(self, name, text):
        m = _BY.get(name)
        if not m: return False, f"unknown setting: {name}"
        try:
            if m["kind"] == "bool": v = text.lower() in ("1", "true", "on", "yes")
            elif m["kind"] == "enum": v = text if text in m["opts"] else int(text)
            else: v = float(text)
            setattr(self, name, v)
            return True, f"{name} = {getattr(self, name)}"
        except (ValueError, IndexError):
            return False, f"bad value for {name}: {text} " + (f"(one of {m['opts']})" if m["opts"] else f"({m['lo']}..{m['hi']})")

    def reset(self):
        for m in _REG: setattr(self, m["name"], m["default"])

    def apply_preset(self, name):
        if name not in PRESETS: return False
        self.reset()
        for k, v in PRESETS[name].items(): setattr(self, k, v)
        return True

    def save(self, path):
        with open(path, "w") as f:
            for k, v in self.as_dict().items():
                f.write(f"{k}={str(v).lower() if isinstance(v, bool) else v}\n")

    def load(self, path):
        with open(path) as f:
            for line in f:
                if "=" in line and not line.startswith("#"):
                    k, v = line.strip().split("=", 1)
                    if k in _BY: self.set_from_string(k, v)


def registry(cat=None): return [m for m in _REG if cat is None or m["cat"] == cat]


def gl_decls():
    return "\n".join(f"uniform {'float' if m['kind'] == 'float' else 'int'} u_{m['name']};" for m in _REG if m["gl"])


def cpp_header():
    rows = []
    for m in _REG:
        d = m["default"]
        d = m["opts"].index(d) if m["kind"] == "enum" else (int(d) if isinstance(d, bool) else d)
        rows.append(f"X({m['name']},{d})")
    enums = ",".join('{"%s",{%s}}' % (m["name"], ",".join('"%s"' % o for o in m["opts"])) for m in _REG if m["opts"])
    return ("// generated by engine_settings.py --cpp\n#define FIELDS(X) \\\n " + " \\\n ".join(rows) + "\n"
            "static const std::map<std::string,std::vector<std::string>> ENUMS={" + enums + "};\n")


if __name__ == "__main__":
    if "--cpp" in sys.argv: print(cpp_header())
    else: print(f"{len(_REG)} settings in {len(CATEGORIES)} categories; {sum(m['gl'] for m in _REG)} auto-uploaded as GLSL uniforms")
