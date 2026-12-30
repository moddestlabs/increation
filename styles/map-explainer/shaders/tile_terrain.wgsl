// Increation v2 — Streaming Slippy-Tile 3D Relief & Depth-Shaded Water Shader
// Supports parent-tile UV sub-rect fallback (zero seams, zero holes while streaming)
// and fast analytical low-sun horizon shadows with zero per-tile compute bake stall.

struct TileUniforms {
    view_proj: mat4x4<f32>,
    camera_pos_km: vec4<f32>,     // xyz = camera world pos in km, w = time_sec
    sun_dir: vec4<f32>,           // xyz = normalized sun dir (Y-up), w = exaggeration
    tile_rect_km: vec4<f32>,      // x = center_x_km, y = center_z_km, z = span_x_km, w = span_z_km
    uv_subrect: vec4<f32>,        // x = u0, y = v0, z = u1, w = v1 (parent fallback sub-quadrant)
    water_colors_deep: vec4<f32>, // #0E2230
    water_colors_shal: vec4<f32>, // #1F5A5C
    clip_plane: vec4<f32>,        // xy = normal in XZ, z = plane offset d, w = active (0..1)
};

@group(0) @binding(0) var<uniform> u: TileUniforms;
@group(0) @binding(1) var<storage, read> height_buf: array<f32>;
@group(0) @binding(2) var albedo_tex: texture_2d<f32>;
@group(0) @binding(3) var water_tex: texture_2d<f32>;
@group(0) @binding(4) var linear_sampler: sampler;

struct VsIn {
    @location(0) uv: vec2<f32>,
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) sample_uv: vec2<f32>,
    @location(1) world_km: vec3<f32>,
    @location(2) elev_m: f32,
};

fn fetch_height_m(uv: vec2<f32>) -> f32 {
    let gw = 256u;
    let gh = 256u;
    let fx = clamp(uv.x * f32(gw - 1u), 0.0, f32(gw - 1u));
    let fy = clamp(uv.y * f32(gh - 1u), 0.0, f32(gh - 1u));
    let x0 = u32(floor(fx));
    let y0 = u32(floor(fy));
    let x1 = min(x0 + 1u, gw - 1u);
    let y1 = min(y0 + 1u, gh - 1u);
    let tx = fx - f32(x0);
    let ty = fy - f32(y0);

    let h00 = height_buf[y0 * gw + x0];
    let h10 = height_buf[y0 * gw + x1];
    let h01 = height_buf[y1 * gw + x0];
    let h11 = height_buf[y1 * gw + x1];
    return mix(mix(h00, h10, tx), mix(h01, h11, tx), ty);
}

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    let sample_uv = mix(u.uv_subrect.xy, u.uv_subrect.zw, in.uv);
    let elev_m = fetch_height_m(sample_uv);

    let x_km = u.tile_rect_km.x + (in.uv.x - 0.5) * u.tile_rect_km.z;
    let z_km = u.tile_rect_km.y + (in.uv.y - 0.5) * u.tile_rect_km.w;
    let y_km = (elev_m * u.sun_dir.w) * 0.001;

    let world = vec3<f32>(x_km, y_km, z_km);
    out.clip_pos = u.view_proj * vec4<f32>(world, 1.0);
    out.sample_uv = sample_uv;
    out.world_km = world;
    out.elev_m = elev_m;
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    if (u.clip_plane.w > 0.01) {
        let side = dot(in.world_km.xz, u.clip_plane.xy) - u.clip_plane.z;
        if (side > 0.0) {
            discard;
        }
    }

    let uv_span = max(vec2<f32>(1e-4), u.uv_subrect.zw - u.uv_subrect.xy);
    let du = 1.0 / 256.0;
    let dv = 1.0 / 256.0;

    let hL = fetch_height_m(in.sample_uv - vec2<f32>(du, 0.0)) * u.sun_dir.w * 0.001;
    let hR = fetch_height_m(in.sample_uv + vec2<f32>(du, 0.0)) * u.sun_dir.w * 0.001;
    let hU = fetch_height_m(in.sample_uv - vec2<f32>(0.0, dv)) * u.sun_dir.w * 0.001;
    let hD = fetch_height_m(in.sample_uv + vec2<f32>(0.0, dv)) * u.sun_dir.w * 0.001;

    // Ground km per texel in the sampled texture (accounts for parent-tile subrect)
    let tex_span_x_km = u.tile_rect_km.z / uv_span.x;
    let tex_span_z_km = u.tile_rect_km.w / uv_span.y;
    let dx_km = max(0.01, (2.0 * tex_span_x_km) / 256.0);
    let dz_km = max(0.01, (2.0 * tex_span_z_km) / 256.0);
    let n = normalize(vec3<f32>((hL - hR) / dx_km, 1.0, (hU - hD) / dz_km));

    let raw_albedo = textureSample(albedo_tex, linear_sampler, in.sample_uv).rgb;
    let water_m = textureSample(water_tex, linear_sampler, in.sample_uv).r;

    // Warm documentary grade (STYLE.md §2-§3)
    let luma = dot(raw_albedo, vec3<f32>(0.299, 0.587, 0.114));
    var land_albedo = mix(vec3<f32>(luma), raw_albedo, 0.84);
    land_albedo = clamp((land_albedo - 0.5) * 1.12 + 0.5, vec3<f32>(0.02), vec3<f32>(0.98));
    land_albedo = land_albedo * vec3<f32>(1.06, 1.01, 0.92);

    // Fast 5-step local horizon shadow march toward the low sun
    let sun_l = normalize(u.sun_dir.xyz);
    let sun_horiz = normalize(vec2<f32>(sun_l.x, sun_l.z));
    let tan_el = sun_l.y / max(0.08, length(vec2<f32>(sun_l.x, sun_l.z)));
    let base_y_km = in.elev_m * u.sun_dir.w * 0.001;
    var shadow = 1.0;
    for (var s: i32 = 1; s <= 5; s = s + 1) {
        let step_px = f32(s) * 2.5;
        let suv = in.sample_uv + sun_horiz * (step_px / 256.0);
        if (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0) {
            let sh_km = fetch_height_m(suv) * u.sun_dir.w * 0.001;
            let dist_km = step_px * (tex_span_x_km / 256.0);
            let ray_y = base_y_km + dist_km * tan_el;
            if (sh_km > ray_y) {
                shadow = min(shadow, smoothstep(0.0, 0.25, (ray_y - sh_km) / max(0.05, dist_km * 0.15) + 0.25));
            }
        }
    }

    let ndl = max(dot(n, sun_l), 0.0);
    let sun_color = vec3<f32>(1.38, 1.16, 0.92);
    let sky_fill = vec3<f32>(0.24, 0.29, 0.36);
    let ground_fill = vec3<f32>(0.16, 0.13, 0.10);
    let hemi = mix(ground_fill, sky_fill, n.y * 0.5 + 0.5);

    let land_lit = land_albedo * (hemi + sun_color * ndl * mix(0.24, 1.0, shadow));

    // Depth-shaded water
    let view_dir = normalize(u.camera_pos_km.xyz - in.world_km);
    let half_vec = normalize(sun_l + view_dir);
    let sea_depth = clamp(-in.elev_m / 600.0, 0.0, 1.0);
    let shallow_mix = mix(u.water_colors_shal.rgb, u.water_colors_deep.rgb, pow(sea_depth, 0.55));
    let water_base = mix(shallow_mix, raw_albedo * vec3<f32>(0.55, 0.85, 0.90), 0.18 * (1.0 - sea_depth));
    let spec = pow(max(dot(vec3<f32>(0.0, 1.0, 0.0), half_vec), 0.0), 18.0) * 0.12 * shadow;
    let water_lit = water_base * (0.45 + 0.65 * max(sun_l.y, 0.25)) + sun_color * spec;

    var col = mix(land_lit, water_lit, smoothstep(0.25, 0.75, water_m));

    // Subtle aerial perspective
    let dist_km = length(u.camera_pos_km.xyz - in.world_km);
    let fog = 1.0 - exp(-dist_km * 0.00055);
    let haze_col = vec3<f32>(0.50, 0.55, 0.60);
    col = mix(col, haze_col, clamp(fog * 0.45, 0.0, 0.45));

    // Clamped below bloom threshold (0.92) so ONLY glowing data ribbons/beacons bloom
    return vec4<f32>(min(col, vec3<f32>(0.90)), 1.0);
}
