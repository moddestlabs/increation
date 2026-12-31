// Increation v2 — Procedural Historical Biome, Hypsometric Relief & Dynamic Sea Shader
// Zero modern satellite imagery: land color is synthesized from true DEM elevation,
// slope, global climate (temperature/moisture), epoch parameters (sea level, paleo-moisture,
// flora growth for Creation/Flood/Historical eras), and a pre-baked seamless periodic RGBA8
// noise texture (R/G = 3-octave C2 FBM, B/A = precomputed micro-normal gradient) with
// early land/water branching for high mobile WebGPU throughput.

struct TileUniforms {
    view_proj: mat4x4<f32>,
    camera_pos_km: vec4<f32>,     // xyz = camera world pos in km, w = time_sec
    sun_dir: vec4<f32>,           // xyz = normalized sun dir (Y-up), w = exaggeration
    tile_rect_km: vec4<f32>,      // x = center_x_km, y = center_z_km, z = span_x_km, w = span_z_km
    uv_subrect: vec4<f32>,        // x = u0, y = v0, z = u1, w = v1 (parent fallback sub-quadrant)
    water_colors_deep: vec4<f32>, // #0E2230
    water_colors_shal: vec4<f32>, // #1F5A5C
    clip_plane: vec4<f32>,        // xy = normal in XZ, z = plane offset d, w = active (0..1)
    geo_bounds: vec4<f32>,        // x = lonMinDeg, y = lonMaxDeg, z = latMaxDeg, w = latMinDeg
    epoch_params: vec4<f32>,      // x = sea_level_m, y = moisture_bias, z = flora_factor, w = temp_bias
    genesis_params: vec4<f32>,    // x = light_factor, y = sky_clear, z = land_emergence, w = celestial_factor
};

@group(0) @binding(0) var<uniform> u: TileUniforms;
@group(0) @binding(1) var<storage, read> height_buf: array<f32>;
@group(0) @binding(2) var water_tex: texture_2d<f32>;
@group(0) @binding(3) var climate_tex: texture_2d<f32>;
@group(0) @binding(4) var linear_sampler: sampler;
@group(0) @binding(5) var climate_sampler: sampler;
@group(0) @binding(6) var noise_tex: texture_2d<f32>;
@group(0) @binding(7) var noise_sampler: sampler;

struct VsIn {
    @location(0) uv: vec2<f32>,
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) sample_uv: vec2<f32>,
    @location(1) world_km: vec3<f32>,
    @location(2) elev_m: f32,
    @location(3) tile_uv: vec2<f32>,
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
    let raw_elev_m = fetch_height_m(sample_uv);
    let land_emergence = clamp(u.genesis_params.z, 0.0, 1.0);
    // Progressive tectonic uplift: highest mountain spines break the surface first,
    // followed by plateaus, hills, and coastal plains rising out of the sea.
    let submerge_m = 3600.0 * pow(1.0 - land_emergence, 1.65);
    let elev_m = raw_elev_m - submerge_m;

    let px = clamp(i32(sample_uv.x * 255.0), 0, 255);
    let py = clamp(i32(sample_uv.y * 255.0), 0, 255);
    let water_cls = textureLoad(water_tex, vec2<i32>(px, py), 0).r;

    let sea_level = u.epoch_params.x;
    var surf_elev = elev_m;
    if (water_cls > 0.75 || sea_level > 1.0 || land_emergence < 0.999) {
        surf_elev = max(elev_m, sea_level);
    }

    let x_km = u.tile_rect_km.x + (in.uv.x - 0.5) * u.tile_rect_km.z;
    let z_km = u.tile_rect_km.y + (in.uv.y - 0.5) * u.tile_rect_km.w;
    let y_km = (surf_elev * u.sun_dir.w) * 0.001;

    let world = vec3<f32>(x_km, y_km, z_km);
    out.clip_pos = u.view_proj * vec4<f32>(world, 1.0);
    out.sample_uv = sample_uv;
    out.world_km = world;
    out.elev_m = elev_m;
    out.tile_uv = in.uv;
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    // Sample water_tex before any non-uniform control flow / discard
    let water_cls = textureSample(water_tex, linear_sampler, in.sample_uv).r;

    if (u.clip_plane.w > 0.01) {
        let side = dot(in.world_km.xz, u.clip_plane.xy) - u.clip_plane.z;
        if (side > 0.0) {
            discard;
        }
    }

    let lon_deg = mix(u.geo_bounds.x, u.geo_bounds.y, in.tile_uv.x);
    let lat_deg = mix(u.geo_bounds.z, u.geo_bounds.w, in.tile_uv.y);
    let geo_p = vec2<f32>(lon_deg, lat_deg);
    let geo_span = max(0.04, abs(u.geo_bounds.y - u.geo_bounds.x));

    // Epoch controls & early water mask classification
    let sea_level = u.epoch_params.x;
    let land_emergence = clamp(u.genesis_params.z, 0.0, 1.0);
    let sea_submerged = smoothstep(sea_level + 1.5, sea_level - 1.5, in.elev_m);
    let ocean_mask = smoothstep(0.70, 0.90, water_cls) * sea_submerged;
    let lake_mask = smoothstep(0.28, 0.45, water_cls) * (1.0 - smoothstep(0.65, 0.80, water_cls)) * smoothstep(0.75, 1.0, land_emergence);
    let flood_mask = select(0.0, sea_submerged, sea_level > 1.0 || land_emergence < 0.999);
    let water_mask = clamp(max(max(ocean_mask, lake_mask), flood_mask), 0.0, 1.0);

    let sun_l = normalize(u.sun_dir.xyz);
    let sun_color = vec3<f32>(1.38, 1.16, 0.92);
    let dist_km = length(u.camera_pos_km.xyz - in.world_km);

    var land_lit = vec3<f32>(0.0);
    var shadow = 1.0;
    var meso_n = 0.5;

    // -------------------------------------------------------------------------
    // Land shading branch (skipped completely on pure open-ocean pixels!)
    // -------------------------------------------------------------------------
    if (water_mask < 0.995) {
        // 2 hardware-filtered noise fetches replace 14 live Simplex noise calls
        let n_macro = textureSampleLevel(noise_tex, noise_sampler, geo_p * 0.12 + vec2<f32>(0.13, 0.27), 0.0);
        let n_meso  = textureSampleLevel(noise_tex, noise_sampler, geo_p * 0.78 + vec2<f32>(0.41, 0.19), 0.0);
        let macro_n = n_macro.r;
        meso_n = n_meso.r;

        let warp = (n_macro.rg - vec2<f32>(0.5)) * 0.0045;
        let clim_uv = vec2<f32>((lon_deg + 180.0) / 360.0 + warp.x, clamp((90.0 - lat_deg) / 180.0 + warp.y, 0.001, 0.999));
        let clim_rg = textureSampleLevel(climate_tex, climate_sampler, clim_uv, 0.0).rg;

        let uv_span = max(vec2<f32>(1e-4), u.uv_subrect.zw - u.uv_subrect.xy);
        let du = 1.0 / 256.0;
        let dv = 1.0 / 256.0;

        // Account for exact clamped UV span at tile borders so normals never drop by 50% along tile seams
        let uvL = max(in.sample_uv.x - du, 0.0);
        let uvR = min(in.sample_uv.x + du, 1.0);
        let uvU = max(in.sample_uv.y - dv, 0.0);
        let uvD = min(in.sample_uv.y + dv, 1.0);

        let hL = fetch_height_m(vec2<f32>(uvL, in.sample_uv.y)) * u.sun_dir.w * 0.001;
        let hR = fetch_height_m(vec2<f32>(uvR, in.sample_uv.y)) * u.sun_dir.w * 0.001;
        let hU = fetch_height_m(vec2<f32>(in.sample_uv.x, uvU)) * u.sun_dir.w * 0.001;
        let hD = fetch_height_m(vec2<f32>(in.sample_uv.x, uvD)) * u.sun_dir.w * 0.001;

        let tex_span_x_km = u.tile_rect_km.z / uv_span.x;
        let tex_span_z_km = u.tile_rect_km.w / uv_span.y;
        let dx_km = max(0.005, (uvR - uvL) * tex_span_x_km);
        let dz_km = max(0.005, (uvD - uvU) * tex_span_z_km);
        let base_n = normalize(vec3<f32>((hL - hR) / dx_km, 1.0, (hU - hD) / dz_km));
        let slope = 1.0 - clamp(base_n.y, 0.0, 1.0);

        let moist_bias = u.epoch_params.y;
        let flora_factor = clamp(u.epoch_params.z, 0.0, 1.0);
        let temp_bias = u.epoch_params.w;

        let fine_weight = clamp(1.0 - (geo_span - 0.5) / 8.0, 0.0, 1.0);
        var detail_n = meso_n;
        if (fine_weight > 0.01) {
            let fine_n = textureSampleLevel(noise_tex, noise_sampler, geo_p * 3.5 + vec2<f32>(0.63, 0.31), 0.0).r;
            detail_n = mix(meso_n, mix(meso_n, fine_n, 0.45), fine_weight);
        }

        // Precomputed isotropic micro-normal bump gradient from noise_tex.ba
        let bump_grad = n_meso.ba * 2.0 - vec2<f32>(1.0);
        let bump_amp = (0.045 + 0.035 * fine_weight) * (1.0 - smoothstep(0.15, 0.55, slope));
        let n = normalize(base_n + vec3<f32>(bump_grad.x * bump_amp, 0.0, bump_grad.y * bump_amp));

        // Elevation-adjusted climate with organic fractal perturbation
        let rel_elev = in.elev_m - sea_level;
        let lapse = max(rel_elev, 0.0) * 0.000145;
        let temp = clamp(clim_rg.r + temp_bias - lapse + (macro_n - 0.5) * 0.08, 0.0, 1.0);
        let raw_moist = clamp(clim_rg.g + moist_bias + (macro_n - 0.5) * 0.16 + (meso_n - 0.5) * 0.08, 0.0, 1.0);
        let moist = raw_moist * flora_factor;

        // Physical / historical atlas biome palette (warm documentary earth tones)
        let col_desert    = vec3<f32>(0.76, 0.63, 0.45);
        let col_steppe    = vec3<f32>(0.64, 0.56, 0.40);
        let col_scrub     = vec3<f32>(0.45, 0.49, 0.31);
        let col_forest    = vec3<f32>(0.25, 0.36, 0.22);
        let col_rainfor   = vec3<f32>(0.18, 0.31, 0.19);
        let col_tundra    = vec3<f32>(0.50, 0.49, 0.43);
        let col_snow      = vec3<f32>(0.88, 0.87, 0.84);
        let col_rock_warm = vec3<f32>(0.53, 0.47, 0.39);
        let col_rock_dark = vec3<f32>(0.37, 0.35, 0.33);
        let col_beach     = vec3<f32>(0.78, 0.69, 0.53);

        var veg_col = mix(col_desert, col_steppe, smoothstep(0.14, 0.34, moist));
        veg_col = mix(veg_col, col_scrub, smoothstep(0.32, 0.54, moist));
        veg_col = mix(veg_col, col_forest, smoothstep(0.52, 0.76, moist));
        veg_col = mix(veg_col, col_rainfor, smoothstep(0.74, 0.94, moist) * smoothstep(0.55, 0.82, temp));

        let lowland_fertility = (1.0 - smoothstep(0.02, 0.14, slope)) * (1.0 - smoothstep(250.0, 1100.0, max(rel_elev, 0.0)));
        veg_col = mix(veg_col, col_scrub * 0.95, lowland_fertility * smoothstep(0.24, 0.50, moist) * 0.22);

        let tundra_w = 1.0 - smoothstep(0.16, 0.36, temp);
        var land_albedo = mix(veg_col, col_tundra, tundra_w * 0.85);

        let rock_col = mix(col_rock_warm, col_rock_dark, smoothstep(900.0, 2800.0, max(rel_elev, 0.0)) * 0.65 + (1.0 - temp) * 0.25);
        let rock_w = smoothstep(0.10, 0.36, slope + (meso_n - 0.5) * 0.06);
        land_albedo = mix(land_albedo, rock_col, rock_w * 0.86);

        let snow_by_temp = 1.0 - smoothstep(0.06, 0.21, temp + (macro_n - 0.5) * 0.06);
        let snow_by_elev = smoothstep(2700.0, 4200.0, rel_elev + (macro_n - 0.5) * 450.0);
        let snow_w = max(snow_by_temp, snow_by_elev) * (1.0 - smoothstep(0.28, 0.55, slope));
        land_albedo = mix(land_albedo, col_snow, snow_w * 0.92);

        let beach_w = (1.0 - smoothstep(0.0, 14.0, abs(rel_elev))) * (1.0 - smoothstep(0.04, 0.16, slope)) * smoothstep(0.20, 0.45, temp);
        land_albedo = mix(land_albedo, col_beach, beach_w * 0.55);

        land_albedo = land_albedo * (0.90 + 0.20 * detail_n);
        let elev_lift = clamp(max(rel_elev, 0.0) / 4200.0, 0.0, 1.0) * 0.08;
        land_albedo = clamp(land_albedo + vec3<f32>(elev_lift * 0.95, elev_lift * 0.90, elev_lift * 0.80), vec3<f32>(0.02), vec3<f32>(0.96));
        land_albedo = land_albedo * vec3<f32>(1.04, 1.00, 0.93);

        // Fast 5-step local horizon shadow march toward the low sun
        let sun_horiz = normalize(vec2<f32>(sun_l.x, sun_l.z));
        let tan_el = sun_l.y / max(0.08, length(vec2<f32>(sun_l.x, sun_l.z)));
        let submerge_m = 3600.0 * pow(1.0 - land_emergence, 1.65);
        let base_y_km = max(in.elev_m, select(in.elev_m, sea_level, water_cls > 0.75 || sea_level > 1.0 || submerge_m > 0.5)) * u.sun_dir.w * 0.001;
        for (var s: i32 = 1; s <= 5; s = s + 1) {
            let step_px = f32(s) * 2.5;
            let suv = in.sample_uv + sun_horiz * (step_px / 256.0);
            if (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0) {
                let sh_km = (fetch_height_m(suv) - submerge_m) * u.sun_dir.w * 0.001;
                let dist_step_km = step_px * (tex_span_x_km / 256.0);
                let ray_y = base_y_km + dist_step_km * tan_el;
                if (sh_km > ray_y) {
                    shadow = min(shadow, smoothstep(0.0, 0.25, (ray_y - sh_km) / max(0.05, dist_step_km * 0.15) + 0.25));
                }
            }
        }

        let ndl = max(dot(n, sun_l), 0.0);
        let sky_fill = vec3<f32>(0.24, 0.29, 0.36);
        let ground_fill = vec3<f32>(0.16, 0.13, 0.10);
        let hemi = mix(ground_fill, sky_fill, n.y * 0.5 + 0.5);
        land_lit = land_albedo * (hemi + sun_color * ndl * mix(0.24, 1.0, shadow));
    }

    // -------------------------------------------------------------------------
    // Water shading branch (skipped completely on pure land pixels!)
    // -------------------------------------------------------------------------
    var water_lit = vec3<f32>(0.0);
    if (water_mask > 0.005) {
        let sea_depth_m = max(0.0, sea_level - in.elev_m);
        let eff_depth_m = select(sea_depth_m, max(sea_depth_m, 42.0), lake_mask > max(ocean_mask, flood_mask));
        let optical_depth = clamp(log2(1.0 + eff_depth_m / 12.0) / log2(1.0 + 2500.0 / 12.0), 0.0, 1.0);

        let view_dir = normalize(u.camera_pos_km.xyz - in.world_km);
        let time = u.camera_pos_km.w;

        let r_scale = 48.0 / max(0.20, pow(geo_span, 0.65));
        let wp1 = lon_deg * r_scale * 1.13 + lat_deg * r_scale * 0.79 + time * 0.75;
        let wp2 = lon_deg * r_scale * 0.68 - lat_deg * r_scale * 1.41 - time * 0.60;
        let wp3 = (lon_deg * 1.9 + lat_deg * 1.3) * r_scale - time * 1.10;
        let dwdx = cos(wp1) * 0.50 + cos(wp2) * 0.35 + cos(wp3) * 0.15;
        let dwdz = cos(wp1) * 0.35 - cos(wp2) * 0.50 + sin(wp3) * 0.15;

        let ripple_amp = clamp(1.0 / (1.0 + dist_km * 0.0018), 0.12, 0.85) * 0.055;
        let water_n = normalize(vec3<f32>(-dwdx * ripple_amp, 1.0, -dwdz * ripple_amp));

        let col_shoal = vec3<f32>(0.105, 0.315, 0.330);
        let col_shelf = vec3<f32>(0.042, 0.160, 0.225);
        let col_deep  = vec3<f32>(0.018, 0.068, 0.125);

        var water_body = mix(col_shoal, col_shelf, smoothstep(0.0, 0.42, optical_depth));
        water_body = mix(water_body, col_deep, smoothstep(0.32, 0.95, optical_depth));

        if (optical_depth < 0.30) {
            let shoal_n = select(textureSampleLevel(noise_tex, noise_sampler, geo_p * 0.78 + vec2<f32>(0.41, 0.19), 0.0).r, meso_n, water_mask < 0.995);
            let shoal_tint = vec3<f32>(0.19, 0.37, 0.36) * (0.92 + 0.16 * shoal_n);
            water_body = mix(water_body, shoal_tint, 0.26 * (1.0 - smoothstep(0.0, 0.30, optical_depth)));
        }

        let water_diffuse = water_body * (0.42 + 0.68 * max(sun_l.y, 0.22));

        let ndv = max(dot(water_n, view_dir), 0.0);
        let fresnel = 0.02 + 0.98 * pow(1.0 - ndv, 4.2);
        let sun_align = max(dot(-view_dir, sun_l), 0.0);
        let sky_refl = mix(vec3<f32>(0.36, 0.48, 0.60), vec3<f32>(0.68, 0.62, 0.54), pow(sun_align, 3.0) * 0.45);

        let half_vec = normalize(sun_l + view_dir);
        let ndh = max(dot(water_n, half_vec), 0.0);
        let glint = (pow(ndh, 52.0) * 0.20 + pow(ndh, 14.0) * 0.055) * mix(0.35, 1.0, shadow);

        water_lit = mix(water_diffuse, sky_refl, clamp(fresnel * 0.58, 0.0, 0.58)) + sun_color * glint;
    }

    var col = mix(land_lit, water_lit, water_mask);

    // Subtle aerial perspective
    let fog = 1.0 - exp(-dist_km * 0.00055);
    let haze_col = vec3<f32>(0.50, 0.55, 0.60);
    col = mix(col, haze_col, clamp(fog * 0.45, 0.0, 0.45));

    // Genesis Day 1-2 atmospheric vapor veil & primordial void -> light reveal
    let light_factor = clamp(u.genesis_params.x, 0.0, 1.0);
    let sky_clear = clamp(u.genesis_params.y, 0.0, 1.0);
    if (sky_clear < 0.999) {
        let time = u.camera_pos_km.w;
        let mist_n = textureSampleLevel(noise_tex, noise_sampler, geo_p * 0.22 + vec2<f32>(time * 0.005, -time * 0.0025), 0.0).r;
        let mist_col = mix(vec3<f32>(0.18, 0.25, 0.34), vec3<f32>(0.68, 0.74, 0.80), smoothstep(0.25, 0.75, mist_n));
        col = mix(col, mist_col, (1.0 - sky_clear) * (0.52 + 0.38 * mist_n));
    }
    col = mix(vec3<f32>(0.004, 0.006, 0.011), col, light_factor);

    // Clamped below bloom threshold (0.92) so ONLY glowing data ribbons/beacons bloom
    return vec4<f32>(min(col, vec3<f32>(0.90)), 1.0);
}
