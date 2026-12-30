// EatsFilm — 3D Map Explainer Terrain & Depth-Shaded Water Shader (STYLE.md §2–§3)

struct TerrainUniforms {
    view_proj: mat4x4<f32>,
    camera_pos_km: vec4<f32>,     // xyz = camera world pos in km, w = time_sec
    sun_dir: vec4<f32>,           // xyz = normalized sun dir (Y-up), w = exaggeration
    region_size_km: vec4<f32>,    // x = width_km, y = height_km, z = grid_w, w = grid_h
    water_colors_deep: vec4<f32>, // #0E2230
    water_colors_shal: vec4<f32>, // #1F5A5C
    clip_plane: vec4<f32>,        // xy = normal in XZ, z = plane offset d, w = active (0..1)
    world_offset: vec4<f32>,      // xy = XZ center offset in km, z = Y bias in km, w = style mode (0=doc)
    inset_cutout: vec4<f32>,      // x = minX, y = minZ, z = maxX, w = maxZ (active when x < z)
};

@group(0) @binding(0) var<uniform> u: TerrainUniforms;
@group(0) @binding(1) var<storage, read> height_buf: array<f32>;
@group(0) @binding(2) var<storage, read> shadow_buf: array<f32>;
@group(0) @binding(3) var albedo_tex: texture_2d<f32>;
@group(0) @binding(4) var water_tex: texture_2d<f32>;
@group(0) @binding(5) var linear_sampler: sampler;

struct VsIn {
    @location(0) uv: vec2<f32>,
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) world_km: vec3<f32>,
    @location(2) elev_m: f32,
};

fn fetch_height_m(uv: vec2<f32>) -> f32 {
    let gw = u32(u.region_size_km.z);
    let gh = u32(u.region_size_km.w);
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

fn fetch_shadow(uv: vec2<f32>) -> f32 {
    let gw = u32(u.region_size_km.z);
    let gh = u32(u.region_size_km.w);
    let fx = clamp(uv.x * f32(gw - 1u), 0.0, f32(gw - 1u));
    let fy = clamp(uv.y * f32(gh - 1u), 0.0, f32(gh - 1u));
    let x0 = u32(floor(fx));
    let y0 = u32(floor(fy));
    let x1 = min(x0 + 1u, gw - 1u);
    let y1 = min(y0 + 1u, gh - 1u);
    let tx = fx - f32(x0);
    let ty = fy - f32(y0);

    let s00 = shadow_buf[y0 * gw + x0];
    let s10 = shadow_buf[y0 * gw + x1];
    let s01 = shadow_buf[y1 * gw + x0];
    let s11 = shadow_buf[y1 * gw + x1];
    return mix(mix(s00, s10, tx), mix(s01, s11, tx), ty);
}

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    let elev_m = fetch_height_m(in.uv);
    // Center region at world_offset.xy in XZ plane (+X = East, +Z = South, +Y = Up)
    let x_km = (in.uv.x - 0.5) * u.region_size_km.x + u.world_offset.x;
    let z_km = (in.uv.y - 0.5) * u.region_size_km.y + u.world_offset.y;
    let y_km = (elev_m * u.sun_dir.w) * 0.001 + u.world_offset.z;

    let world = vec3<f32>(x_km, y_km, z_km);
    out.clip_pos = u.view_proj * vec4<f32>(world, 1.0);
    out.uv = in.uv;
    out.world_km = world;
    out.elev_m = elev_m;
    return out;
}

fn aces_tonemap(x: vec3<f32>) -> vec3<f32> {
    let a = 2.51;
    let b = 0.03;
    let c = 2.43;
    let d = 0.59;
    let e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), vec3<f32>(0.0), vec3<f32>(1.0));
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    // Optional cross-section clip plane ("cut the map open", STYLE.md §8)
    if (u.clip_plane.w > 0.01) {
        let side = dot(in.world_km.xz, u.clip_plane.xy) - u.clip_plane.z;
        if (side > 0.0) {
            discard;
        }
    }

    // Optional nested high-res inset cutout (STYLE.md §2: coarse mesh discards under fine inset)
    if (u.inset_cutout.x < u.inset_cutout.z) {
        if (in.world_km.x > u.inset_cutout.x && in.world_km.x < u.inset_cutout.z &&
            in.world_km.z > u.inset_cutout.y && in.world_km.z < u.inset_cutout.w) {
            discard;
        }
    }

    let gw = u.region_size_km.z;
    let gh = u.region_size_km.w;
    let du = 1.0 / gw;
    let dv = 1.0 / gh;

    // Sobel-like central difference normal in km space
    let hL = fetch_height_m(in.uv - vec2<f32>(du, 0.0)) * u.sun_dir.w * 0.001;
    let hR = fetch_height_m(in.uv + vec2<f32>(du, 0.0)) * u.sun_dir.w * 0.001;
    let hU = fetch_height_m(in.uv - vec2<f32>(0.0, dv)) * u.sun_dir.w * 0.001;
    let hD = fetch_height_m(in.uv + vec2<f32>(0.0, dv)) * u.sun_dir.w * 0.001;

    let dx_km = (2.0 * u.region_size_km.x) / gw;
    let dz_km = (2.0 * u.region_size_km.y) / gh;
    let n = normalize(vec3<f32>((hL - hR) / dx_km, 1.0, (hU - hD) / dz_km));

    let raw_albedo = textureSample(albedo_tex, linear_sampler, in.uv).rgb;
    let water_m = textureSample(water_tex, linear_sampler, in.uv).r;
    let baked_shadow = fetch_shadow(in.uv);

    // Warm documentary grade: slightly reduced saturation, gentle contrast boost, warm sand cast
    let luma = dot(raw_albedo, vec3<f32>(0.299, 0.587, 0.114));
    var land_albedo = mix(vec3<f32>(luma), raw_albedo, 0.82);
    land_albedo = clamp((land_albedo - 0.5) * 1.12 + 0.5, vec3<f32>(0.02), vec3<f32>(0.98));
    land_albedo = land_albedo * vec3<f32>(1.06, 1.01, 0.92);

    // Sun & hemisphere fill
    let sun_l = normalize(u.sun_dir.xyz);
    let ndl = max(dot(n, sun_l), 0.0);
    let sun_color = vec3<f32>(1.38, 1.16, 0.92);
    let sky_fill = vec3<f32>(0.24, 0.29, 0.36);
    let ground_fill = vec3<f32>(0.16, 0.13, 0.10);
    let hemi = mix(ground_fill, sky_fill, n.y * 0.5 + 0.5);

    let land_lit = land_albedo * (hemi + sun_color * ndl * mix(0.18, 1.0, baked_shadow));

    // Depth-shaded water (Mediterranean + Sea of Galilee basin)
    let view_dir = normalize(u.camera_pos_km.xyz - in.world_km);
    let half_vec = normalize(sun_l + view_dir);
    // Depth factor: deeper water -> navy (#0E2230), coastal shallows -> teal (#1F5A5C)
    let sea_depth = clamp(-in.elev_m / 600.0, 0.0, 1.0);
    let shallow_mix = mix(u.water_colors_shal.rgb, u.water_colors_deep.rgb, pow(sea_depth, 0.55));
    let water_base = mix(shallow_mix, raw_albedo * vec3<f32>(0.55, 0.85, 0.90), 0.18 * (1.0 - sea_depth));
    // Soft high-roughness sheen (avoids sun-glint bloom blob per STYLE.md §9)
    let spec = pow(max(dot(vec3<f32>(0.0, 1.0, 0.0), half_vec), 0.0), 18.0) * 0.12 * baked_shadow;
    let water_lit = water_base * (0.45 + 0.65 * max(sun_l.y, 0.25)) + sun_color * spec;

    var col = mix(land_lit, water_lit, smoothstep(0.25, 0.75, water_m));

    // Atmospheric aerial perspective (subtle warm haze with distance)
    let dist_km = length(u.camera_pos_km.xyz - in.world_km);
    let fog = 1.0 - exp(-dist_km * 0.0045);
    let haze_col = vec3<f32>(0.52, 0.56, 0.60);
    col = mix(col, haze_col, clamp(fog * 0.55, 0.0, 0.55));

    // Output linear HDR (clamped below bloom threshold 0.92 so ONLY glowing data ribbons/beacons bloom)
    return vec4<f32>(min(col, vec3<f32>(0.90)), 1.0);
}
