// EatsFilm / Increation — Whole-Earth Globe, Creation Days 1-6 & Pangaea Tectonic Warp Shader
// Ray-sphere intersection for infinite 4K edge smoothness, Fresnel atmosphere rim,
// day/night terminator, crisp 3D sub-pixel multi-magnitude starfield,
// DEM-driven progressive Day 3 landmass uplift (mountain spines -> highlands -> coasts),
// and inverse-plate Pangaea -> Modern continental drift.

struct GlobeUniforms {
    viewport: vec4<f32>,        // x = width, y = height, z = fov_rad, w = time_sec
    cam_geo: vec4<f32>,         // x = lat_rad, y = lon_rad, z = alt_km, w = globe_blend (0..1)
    beacon_geo: vec4<f32>,      // x = beacon_lat_rad, y = beacon_lon_rad, z = sun_lon_rad, w = show_beacon
    genesis_params: vec4<f32>,  // x = light_factor, y = land_emergence, z = flora_factor, w = celestial_factor
    tectonic_params: vec4<f32>, // x = tectonic_progress (0=Pangaea, 1=Modern), y = sky_clear, z = sea_level_m, w = moisture_bias
};

@group(0) @binding(0) var<uniform> u: GlobeUniforms;
@group(0) @binding(1) var earth_tex: texture_2d<f32>; // rgb = albedo, a = packed global DEM elevation (64/255 = sea level)
@group(0) @binding(2) var earth_sampler: sampler;

struct VsOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_main(@builtin(vertex_index) vid: u32) -> VsOut {
    var p = array<vec2<f32>, 3>(
        vec2<f32>(-1.0, -1.0),
        vec2<f32>( 3.0, -1.0),
        vec2<f32>(-1.0,  3.0)
    );
    var out: VsOut;
    out.pos = vec4<f32>(p[vid], 0.0, 1.0);
    out.uv = p[vid] * 0.5 + 0.5;
    return out;
}

fn geo_to_dir(lat: f32, lon: f32) -> vec3<f32> {
    let cl = cos(lat);
    return vec3<f32>(cl * sin(lon), sin(lat), cl * cos(lon));
}

fn hash33(p3: vec3<f32>) -> vec3<f32> {
    var p = fract(p3 * vec3<f32>(0.1031, 0.1030, 0.0973));
    p = p + vec3<f32>(dot(p, p.yxz + vec3<f32>(33.33)));
    return fract((p.xxy + p.yxx) * p.zyx);
}

// Smooth 3D value noise for primordial vapor/cloud veil & organic coastal micro-detail
fn noise3d(p: vec3<f32>) -> f32 {
    let i = floor(p);
    let f = fract(p);
    let u3 = f * f * (vec3<f32>(3.0) - 2.0 * f);
    let n000 = hash33(i + vec3<f32>(0.0, 0.0, 0.0)).x;
    let n100 = hash33(i + vec3<f32>(1.0, 0.0, 0.0)).x;
    let n010 = hash33(i + vec3<f32>(0.0, 1.0, 0.0)).x;
    let n110 = hash33(i + vec3<f32>(1.0, 1.0, 0.0)).x;
    let n001 = hash33(i + vec3<f32>(0.0, 0.0, 1.0)).x;
    let n101 = hash33(i + vec3<f32>(1.0, 0.0, 1.0)).x;
    let n011 = hash33(i + vec3<f32>(0.0, 1.0, 1.0)).x;
    let n111 = hash33(i + vec3<f32>(1.0, 1.0, 1.0)).x;
    let nx00 = mix(n000, n100, u3.x);
    let nx10 = mix(n010, n110, u3.x);
    let nx01 = mix(n001, n101, u3.x);
    let nx11 = mix(n011, n111, u3.x);
    return mix(mix(nx00, nx10, u3.y), mix(nx01, nx11, u3.y), u3.z);
}

fn fbm3d(p: vec3<f32>) -> f32 {
    var v = 0.0;
    var a = 0.5;
    var q = p;
    for (var i: i32 = 0; i < 4; i = i + 1) {
        v = v + a * noise3d(q);
        q = q * 2.04 + vec3<f32>(13.1, 7.7, 19.3);
        a = a * 0.5;
    }
    return v;
}

// Crisp sub-pixel 3D starfield layer anchored to ray direction (rotates naturally with globe)
fn star_layer(rd: vec3<f32>, grid_scale: f32, density_thresh: f32, size_px: f32, px_rad: f32, time: f32) -> vec3<f32> {
    let a = abs(rd);
    var face_uv: vec2<f32>;
    var face_id: f32;
    if (a.x >= a.y && a.x >= a.z) {
        face_uv = rd.yz / a.x;
        face_id = select(0.0, 1.0, rd.x > 0.0);
    } else if (a.y >= a.x && a.y >= a.z) {
        face_uv = rd.xz / a.y;
        face_id = select(2.0, 3.0, rd.y > 0.0);
    } else {
        face_uv = rd.xy / a.z;
        face_id = select(4.0, 5.0, rd.z > 0.0);
    }

    let p = (face_uv * 0.5 + vec2<f32>(0.5)) * grid_scale;
    let cell = floor(p);
    let local = fract(p);

    let h = hash33(vec3<f32>(cell, face_id * 17.3 + grid_scale * 0.1));
    if (h.x < density_thresh) {
        return vec3<f32>(0.0);
    }

    let center = vec2<f32>(0.2 + h.y * 0.6, 0.2 + h.z * 0.6);
    let d_cell = length(local - center);

    let face_stretch = 1.0 + 0.5 * dot(face_uv, face_uv);
    let cell_per_px = px_rad * grid_scale * 0.5 * face_stretch;
    let d_px = d_cell / max(cell_per_px, 1e-5);

    let h2 = hash33(vec3<f32>(cell + vec2<f32>(19.7), face_id * 31.1));
    let mag_t = pow(h2.x, 3.2);
    let radius = mix(0.45, size_px, mag_t);
    let core = exp(-pow(d_px / max(radius, 0.35), 2.0));
    if (core < 0.01) {
        return vec3<f32>(0.0);
    }

    let twinkle = 0.84 + 0.16 * sin(time * (1.2 + h2.y * 2.4) + h2.z * 6.2831853);
    let brightness = mix(0.14, 1.15, mag_t) * twinkle;

    let warm = vec3<f32>(1.00, 0.86, 0.72);
    let neutral = vec3<f32>(0.96, 0.97, 1.00);
    let cool = vec3<f32>(0.76, 0.86, 1.00);
    let tint = select(mix(warm, neutral, h2.y * 2.0), mix(neutral, cool, (h2.y - 0.5) * 2.0), h2.y > 0.5);

    return tint * core * brightness;
}

fn wrap_lon_deg(lon: f32) -> f32 {
    return lon - 360.0 * floor((lon + 180.0) / 360.0);
}

// Sample earth texture RGBA: rgb = albedo, a = packed DEM elevation (64/255 = 0.251 = sea level)
fn sample_earth_rgba_deg(lat_deg: f32, lon_deg: f32) -> vec4<f32> {
    let eu = fract(lon_deg / 360.0 + 0.5);
    let ev = clamp(0.5 - lat_deg / 180.0, 0.001, 0.999);
    return textureSampleLevel(earth_tex, earth_sampler, vec2<f32>(eu, ev), 0.0);
}

// Land weight combining packed DEM (> sea level) and RGB contrast
fn land_weight_from_sample(rgba: vec4<f32>) -> f32 {
    let dem_land = smoothstep(0.244, 0.258, rgba.a);
    let blue_dom = rgba.b - max(rgba.r, rgba.g * 0.92);
    let luma = dot(rgba.rgb, vec3<f32>(0.299, 0.587, 0.114));
    let rgb_land = clamp(1.0 - smoothstep(0.015, 0.072, blue_dom) * (1.0 - smoothstep(0.24, 0.44, luma)), 0.0, 1.0);
    return clamp(max(dem_land, rgb_land * 0.85), 0.0, 1.0);
}

fn box_mask(lat: f32, lon: f32, lat_min: f32, lat_max: f32, lon_min: f32, lon_max: f32) -> f32 {
    let m_lat = smoothstep(lat_min - 2.0, lat_min + 2.0, lat) * (1.0 - smoothstep(lat_max - 2.0, lat_max + 2.0, lat));
    let m_lon = smoothstep(lon_min - 2.5, lon_min + 2.5, lon) * (1.0 - smoothstep(lon_max - 2.5, lon_max + 2.5, lon));
    return m_lat * m_lon;
}

fn inv_plate_deg(lat: f32, lon: f32, piv_lat: f32, piv_lon: f32, d_lat: f32, d_lon: f32, rot_deg: f32, drift: f32) -> vec2<f32> {
    let cur_piv_lat = piv_lat + d_lat * drift;
    let cur_piv_lon = wrap_lon_deg(piv_lon + d_lon * drift);
    let cos_p = max(0.25, cos(cur_piv_lat * 0.01745329));

    let dx = wrap_lon_deg(lon - cur_piv_lon) * cos_p;
    let dy = lat - cur_piv_lat;

    let ang = -rot_deg * drift * 0.01745329;
    let ca = cos(ang);
    let sa = sin(ang);
    let rx = dx * ca - dy * sa;
    let ry = dx * sa + dy * ca;

    let mod_cos = max(0.25, cos(piv_lat * 0.01745329));
    let m_lat = piv_lat + ry;
    let m_lon = wrap_lon_deg(piv_lon + rx / mod_cos);
    return vec2<f32>(m_lat, m_lon);
}

struct TectonicSample {
    rgb: vec3<f32>,
    land_w: f32,
    elev_norm: f32, // Packed DEM elevation [0..1], 0.251 = sea level, 1.0 = 6000m
};

// Evaluate Pangaea -> Modern tectonic assembly via inverse plate lookup
fn sample_tectonic_earth(lat_deg: f32, lon_deg: f32, tectonic_progress: f32) -> TectonicSample {
    let drift = clamp(1.0 - tectonic_progress, 0.0, 1.0);
    if (drift <= 0.001) {
        let rgba = sample_earth_rgba_deg(lat_deg, lon_deg);
        return TectonicSample(rgba.rgb, land_weight_from_sample(rgba), rgba.a);
    }

    var accum_rgb = vec3<f32>(0.0);
    var accum_w = 0.0;
    var max_elev = 0.05;

    // Plate 0: Africa (Central Pangaea Anchor)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 2.0, 20.0, 0.0, 0.0, 0.0, drift);
        var m = box_mask(p.x, p.y, -36.0, 36.5, -19.0, 52.0);
        m = m * (1.0 - box_mask(p.x, p.y, 12.0, 36.5, 34.0, 56.0));
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 1: South America (fits into Gulf of Guinea / West Africa)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, -16.0, -58.0, 4.0, 44.0, -18.0, drift);
        let m = box_mask(p.x, p.y, -57.0, 13.0, -83.0, -33.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 2: North America (fits against NW Africa & Western Europe)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 42.0, -98.0, -14.0, 64.0, 24.0, drift);
        var m = box_mask(p.x, p.y, 12.0, 74.0, -168.0, -52.0);
        m = m * (1.0 - box_mask(p.x, p.y, 58.0, 84.0, -74.0, -10.0));
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 3: Greenland
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 72.0, -42.0, -16.0, 36.0, 18.0, drift);
        let m = box_mask(p.x, p.y, 58.0, 84.0, -74.0, -10.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 4: Eurasia (Europe + Asia, excluding India & Arabia)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 50.0, 62.0, -8.0, -14.0, -8.0, drift);
        var m = box_mask(p.x, p.y, 6.0, 78.0, -12.0, 178.0);
        m = m * (1.0 - box_mask(p.x, p.y, -36.0, 36.5, -19.0, 35.0));
        m = m * (1.0 - box_mask(p.x, p.y, 12.0, 34.0, 34.0, 60.0));
        m = m * (1.0 - box_mask(p.x, p.y, 5.0, 30.0, 66.0, 92.0));
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 5: Arabia (closes Red Sea against NE Africa)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 23.0, 45.0, -3.0, -5.0, 6.0, drift);
        let m = box_mask(p.x, p.y, 12.0, 34.0, 34.0, 60.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 6: India (docks from Gondwana near East Africa / Antarctica north into Asia)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, 20.0, 78.0, -46.0, -34.0, -28.0, drift);
        let m = box_mask(p.x, p.y, 5.0, 30.0, 66.0, 92.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 7: Australia (nested against Antarctica & India in Gondwana)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, -25.0, 134.0, -28.0, -68.0, -22.0, drift);
        let m = box_mask(p.x, p.y, -45.0, -8.0, 110.0, 156.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    // Plate 8: Antarctica (nestled up against southern Gondwana)
    {
        let p = inv_plate_deg(lat_deg, lon_deg, -78.0, 20.0, 22.0, 0.0, 0.0, drift);
        let m = box_mask(p.x, p.y, -90.0, -62.0, -180.0, 180.0);
        if (m > 0.01) {
            let rgba = sample_earth_rgba_deg(p.x, p.y);
            let w = m * land_weight_from_sample(rgba);
            accum_rgb = accum_rgb + rgba.rgb * w;
            accum_w = accum_w + w;
            max_elev = max(max_elev, mix(0.05, rgba.a, m));
        }
    }

    let deep_ocean = vec3<f32>(0.025, 0.082, 0.145);
    let land_w = clamp(accum_w, 0.0, 1.0);
    let land_rgb = select(deep_ocean, accum_rgb / max(accum_w, 1e-4), accum_w > 0.01);
    return TectonicSample(mix(deep_ocean, land_rgb, land_w), land_w, max_elev);
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let blend = u.cam_geo.w;
    if (blend <= 0.002) {
        discard;
    }

    let light_factor     = clamp(u.genesis_params.x, 0.0, 1.0);
    let land_emergence   = clamp(u.genesis_params.y, 0.0, 1.0);
    let flora_factor     = clamp(u.genesis_params.z, 0.0, 1.0);
    let celestial_factor = clamp(u.genesis_params.w, 0.0, 1.0);
    let tectonic_prog    = clamp(u.tectonic_params.x, 0.0, 1.0);
    let sky_clear        = clamp(u.tectonic_params.y, 0.0, 1.0);

    let aspect = u.viewport.x / max(1.0, u.viewport.y);
    let ndc = vec2<f32>(in.uv.x * 2.0 - 1.0, in.uv.y * 2.0 - 1.0);
    let tan_half = tan(u.viewport.z * 0.5);

    let R_KM = 6371.0;
    let target_dir = geo_to_dir(u.cam_geo.x, u.cam_geo.y);
    let cam_dist = 1.0 + max(0.012, u.cam_geo.z / R_KM);
    let cam_pos = target_dir * cam_dist;

    let fwd = -target_dir;
    let world_up = vec3<f32>(0.0, 1.0, 0.0);
    let right = normalize(cross(fwd, world_up));
    let up = cross(right, fwd);

    let rd = normalize(fwd + right * (ndc.x * aspect * tan_half) + up * (ndc.y * tan_half));

    let b = dot(cam_pos, rd);
    let c = dot(cam_pos, cam_pos) - 1.0;
    let disc = b * b - c;

    // Deep space background + Day 4 starfield reveal
    let time = u.viewport.w;
    let px_rad = (2.0 * tan_half) / max(1.0, u.viewport.y);
    let stars_fine = star_layer(rd, 260.0, 0.90, 0.85, px_rad, time) * 0.65;
    let stars_main = star_layer(rd, 130.0, 0.94, 1.25, px_rad, time);
    var col = vec3<f32>(0.008, 0.012, 0.020) * (0.15 + 0.85 * light_factor)
            + (stars_fine + stars_main) * celestial_factor;

    // Outer atmospheric halo around the limb (grows with Day 1 light & Day 2 expanse)
    let closest = length(cam_pos - rd * min(0.0, b));
    let limb_glow = exp(-max(0.0, closest - 1.0) * 28.0) * 0.55 * light_factor * (0.35 + 0.65 * sky_clear);
    col = col + vec3<f32>(0.24, 0.46, 0.72) * limb_glow;

    if (disc > 0.0) {
        let t = -b - sqrt(disc);
        if (t > 0.0) {
            let hit = cam_pos + rd * t;
            let n = normalize(hit);

            let lat_rad = asin(clamp(n.y, -1.0, 1.0));
            let lon_rad = atan2(n.x, n.z);
            let lat_deg = lat_rad * 57.2957795;
            let lon_deg = lon_rad * 57.2957795;

            // Sample tectonic Earth (identity when tectonic_prog == 1.0, Pangaea at 0.0)
            let tec = sample_tectonic_earth(lat_deg, lon_deg, tectonic_prog);
            var raw_rgb = tec.rgb;
            var land_w = tec.land_w;
            let elev_norm = tec.elev_norm;

            // Day 3: Progressive DEM-driven landmass uplift from the sea!
            // Mountain spines (high elev_norm) breach the ocean first, then plateaus, then coastal plains.
            let deep_ocean = vec3<f32>(0.020, 0.072, 0.135);
            let shelf_ocean = vec3<f32>(0.075, 0.255, 0.305);
            let surf_noise = fbm3d(n * 5.0 + vec3<f32>(1.7, 3.2, 5.1));

            var ocean_col = deep_ocean;
            if (land_emergence < 0.999) {
                // Sea-level threshold lowers from 0.95 (highest peaks) down to 0.251 (sea level)
                let sea_thresh = mix(0.95, 0.251, pow(land_emergence, 0.72));
                // Slight organic perturbation so coastlines break unevenly rather than strictly contour-banded
                let eff_elev = elev_norm + (surf_noise - 0.5) * 0.045;
                let emerged = smoothstep(sea_thresh - 0.018, sea_thresh + 0.018, eff_elev);
                // Shallow turquoise shoal glow right beneath the rising continental shelves
                let shelf_glow = smoothstep(sea_thresh - 0.14, sea_thresh, eff_elev) * (1.0 - emerged) * smoothstep(0.0, 0.15, land_emergence);
                ocean_col = mix(deep_ocean, shelf_ocean, shelf_glow * 0.85);
                land_w = land_w * emerged * smoothstep(0.0, 0.06, land_emergence);
            }

            // Day 3 (part 2): Barren ochre/basalt earth blooms into verdant vegetation
            if (flora_factor < 0.999 && land_w > 0.01) {
                let luma_l = dot(raw_rgb, vec3<f32>(0.299, 0.587, 0.114));
                let barren_col = mix(vec3<f32>(0.36, 0.30, 0.24), vec3<f32>(0.68, 0.56, 0.41), clamp(luma_l * 1.35, 0.0, 1.0));
                let bloom_wave = smoothstep((1.0 - flora_factor) - 0.20, (1.0 - flora_factor) + 0.15, surf_noise);
                raw_rgb = mix(barren_col, raw_rgb, clamp(flora_factor * (0.35 + 0.65 * bloom_wave), 0.0, 1.0));
            }

            var surface_tex = mix(ocean_col, raw_rgb, land_w);

            let luma = dot(surface_tex, vec3<f32>(0.299, 0.587, 0.114));
            var earth_col = mix(vec3<f32>(luma), surface_tex, 0.85) * vec3<f32>(1.05, 1.00, 0.94);

            // Day 1-2: Primordial vapor / cloud shroud over the waters ("waters above")
            if (sky_clear < 0.999) {
                let cloud_n = fbm3d(n * 3.8 + vec3<f32>(time * 0.03, -time * 0.015, 2.4));
                let mist_col = mix(vec3<f32>(0.16, 0.24, 0.34), vec3<f32>(0.76, 0.82, 0.88), smoothstep(0.28, 0.78, cloud_n));
                let mist_alpha = (1.0 - sky_clear) * (0.45 + 0.55 * smoothstep(0.25, 0.75, cloud_n));
                earth_col = mix(earth_col, mist_col, mist_alpha);
            }

            // Warm low-sun terminator (soft diffuse light on Days 1-3, crisp solar terminator from Day 4 onward)
            let sun_dir = normalize(geo_to_dir(0.28, u.beacon_geo.z));
            let ndl = dot(n, sun_dir);
            let day_lit_solar = smoothstep(-0.18, 0.35, ndl);
            let day_lit_diffuse = mix(0.45, 0.88, smoothstep(-0.6, 0.6, ndl));
            let day_lit = mix(day_lit_diffuse, day_lit_solar, celestial_factor);

            let night_col = vec3<f32>(0.014, 0.024, 0.042);
            earth_col = mix(night_col, earth_col * vec3<f32>(1.25, 1.12, 0.96), day_lit);

            // Day 1: Void darkness -> "Let there be light"
            let void_col = vec3<f32>(0.004, 0.006, 0.011);
            earth_col = mix(void_col, earth_col, light_factor);

            // Thin Fresnel atmospheric rim
            let fresnel = pow(1.0 - max(dot(n, -rd), 0.0), 3.6);
            let atmo = mix(vec3<f32>(0.22, 0.48, 0.78), vec3<f32>(0.95, 0.65, 0.32), smoothstep(-0.1, 0.2, ndl) * 0.35 * celestial_factor);
            earth_col = earth_col + atmo * fresnel * 0.85 * light_factor;

            // Optional glowing amber spotlight beacon (controlled by beacon_geo.w)
            if (u.beacon_geo.w > 0.01) {
                let b_dir = geo_to_dir(u.beacon_geo.x, u.beacon_geo.y);
                let ang = acos(clamp(dot(n, b_dir), -1.0, 1.0));
                let beacon_core = exp(-pow(ang / 0.009, 2.0)) * 2.4;
                let pulse = fract(u.viewport.w * 0.45);
                let ring_r = 0.006 + pulse * 0.032;
                let beacon_ring = exp(-pow((ang - ring_r) / 0.003, 2.0)) * (1.0 - pulse) * 1.4;
                earth_col = earth_col + vec3<f32>(1.0, 0.65, 0.24) * (beacon_core + beacon_ring) * u.beacon_geo.w;
            }

            col = earth_col;
        }
    }

    return vec4<f32>(col, blend);
}
