// EatsFilm — "Cut the Map Open" Cross-Section Wall Shader (STYLE.md §2 & §8)
// Renders finely striated bedrock below the elevation profile, a glowing amber terrain
// floor line, translucent depth-contoured water, and a bright pale-blue water surface line.

struct CrossUniforms {
    view_proj: mat4x4<f32>,
    params: vec4<f32>, // x = water_level_m, y = floor_m, z = cut_progress (0..1), w = exaggeration
};

@group(0) @binding(0) var<uniform> u: CrossUniforms;

struct VsIn {
    @location(0) pos_km: vec3<f32>,
    @location(1) elev_m: f32,      // Actual world elevation of this vertex in meters
    @location(2) surface_m: f32,   // Terrain surface elevation at this column in meters
    @location(3) s_norm: f32,      // Normalized distance along transect (0..1)
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) elev_m: f32,
    @location(1) surface_m: f32,
    @location(2) s_norm: f32,
};

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    out.clip_pos = u.view_proj * vec4<f32>(in.pos_km, 1.0);
    out.elev_m = in.elev_m;
    out.surface_m = in.surface_m;
    out.s_norm = in.s_norm;
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let alpha = u.params.z;
    if (alpha <= 0.01) {
        discard;
    }

    let water_lvl = u.params.x;
    let e = in.elev_m;
    let surf = in.surface_m;

    // Above both terrain and water -> discard
    if (e > max(surf, water_lvl) + 6.0) {
        discard;
    }

    // Water cross-section zone (e.g., Sea of Galilee basin below -209m)
    if (e > surf && e <= water_lvl + 6.0) {
        let depth_below = max(0.0, water_lvl - e);
        let t_depth = clamp(depth_below / 80.0, 0.0, 1.0);
        var wcol = mix(vec3<f32>(0.12, 0.36, 0.40), vec3<f32>(0.05, 0.14, 0.22), t_depth);

        // Faint horizontal contour every 25 m
        let contour = 1.0 - smoothstep(0.0, 1.4, abs(fract(e / 25.0) - 0.5) * 25.0);
        wcol = wcol + vec3<f32>(0.35, 0.55, 0.65) * contour * 0.28;

        // Bright water surface line (#BCDBE6)
        let top_line = 1.0 - smoothstep(0.0, 5.0, abs(e - water_lvl));
        wcol = mix(wcol, vec3<f32>(0.85, 0.96, 1.0) * 1.35, top_line);

        return vec4<f32>(wcol, 0.88 * alpha);
    }

    // Finely striated basalt / limestone rock strata below the terrain profile
    let strata = 0.5 + 0.5 * sin(e * 0.14 + sin(in.s_norm * 18.0) * 1.4);
    let fine = 0.5 + 0.5 * sin(e * 0.55);
    var rock = mix(vec3<f32>(0.08, 0.07, 0.065), vec3<f32>(0.16, 0.135, 0.115), strata * 0.65 + fine * 0.35);

    // Subtle elevation grid lines every 100 m
    let grid = 1.0 - smoothstep(0.0, 2.2, abs(fract(e / 100.0) - 0.5) * 100.0);
    rock = rock + vec3<f32>(0.22, 0.19, 0.16) * grid * 0.25;

    // Warm amber terrain profile line along the top edge (exceeds 1.0 slightly for crisp glow)
    let profile_line = 1.0 - smoothstep(0.0, 10.0, abs(e - surf));
    rock = mix(rock, vec3<f32>(1.25, 0.82, 0.34), profile_line);

    return vec4<f32>(rock, alpha);
}
