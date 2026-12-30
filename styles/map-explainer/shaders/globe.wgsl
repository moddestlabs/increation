// EatsFilm — Whole-Earth Globe & Atmospheric Dissolve Shader (STYLE.md §2 & §8)
// Ray-sphere intersection for infinite 4K edge smoothness, Fresnel atmosphere rim,
// day/night terminator, star field, and Levant amber beacon.

struct GlobeUniforms {
    viewport: vec4<f32>,    // x = width, y = height, z = fov_rad, w = time_sec
    cam_geo: vec4<f32>,     // x = lat_rad, y = lon_rad, z = alt_km, w = globe_blend (0..1)
    beacon_geo: vec4<f32>,  // x = beacon_lat_rad, y = beacon_lon_rad, z = sun_lon_rad, w = 0
};

@group(0) @binding(0) var<uniform> u: GlobeUniforms;
@group(0) @binding(1) var earth_tex: texture_2d<f32>;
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

fn hash21(p: vec2<f32>) -> f32 {
    var q = fract(p * vec2<f32>(123.34, 456.21));
    q = q + dot(q, q + 45.32);
    return fract(q.x * q.y);
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let blend = u.cam_geo.w;
    if (blend <= 0.002) {
        discard;
    }

    let aspect = u.viewport.x / max(1.0, u.viewport.y);
    let ndc = vec2<f32>(in.uv.x * 2.0 - 1.0, in.uv.y * 2.0 - 1.0);
    let tan_half = tan(u.viewport.z * 0.5);

    // Sphere of radius 1.0 = 6371 km
    let R_KM = 6371.0;
    let target_dir = geo_to_dir(u.cam_geo.x, u.cam_geo.y);
    let cam_dist = 1.0 + max(0.012, u.cam_geo.z / R_KM);
    let cam_pos = target_dir * cam_dist;

    // Orthonormal basis looking straight toward Earth center (North up)
    let fwd = -target_dir;
    let world_up = vec3<f32>(0.0, 1.0, 0.0);
    let right = normalize(cross(fwd, world_up));
    let up = cross(right, fwd);

    let rd = normalize(fwd + right * (ndc.x * aspect * tan_half) + up * (ndc.y * tan_half));

    // Ray-sphere intersection against unit sphere
    let b = dot(cam_pos, rd);
    let c = dot(cam_pos, cam_pos) - 1.0;
    let disc = b * b - c;

    // Deep space background + crisp stars
    let star_cell = floor((in.uv * vec2<f32>(aspect, 1.0)) * 220.0);
    let star_rnd = hash21(star_cell);
    let star_val = select(0.0, pow(star_rnd, 18.0) * 1.4, star_rnd > 0.992);
    var col = vec3<f32>(0.010, 0.015, 0.024) + vec3<f32>(0.85, 0.90, 1.0) * star_val;

    // Outer atmospheric halo around the limb
    let closest = length(cam_pos - rd * min(0.0, b));
    let limb_glow = exp(-max(0.0, closest - 1.0) * 28.0) * 0.55;
    col = col + vec3<f32>(0.24, 0.46, 0.72) * limb_glow;

    if (disc > 0.0) {
        let t = -b - sqrt(disc);
        if (t > 0.0) {
            let hit = cam_pos + rd * t;
            let n = normalize(hit);

            // Equirectangular UV matching fetch_world.py
            let lat = asin(clamp(n.y, -1.0, 1.0));
            let lon = atan2(n.x, n.z);
            let eu = fract(lon / 6.2831853 + 0.5);
            let ev = clamp(0.5 - lat / 3.14159265, 0.001, 0.999);

            let tex = textureSampleLevel(earth_tex, earth_sampler, vec2<f32>(eu, ev), 0.0).rgb;
            let luma = dot(tex, vec3<f32>(0.299, 0.587, 0.114));
            var earth_col = mix(vec3<f32>(luma), tex, 0.85) * vec3<f32>(1.05, 1.00, 0.94);

            // Warm low-sun terminator
            let sun_dir = normalize(geo_to_dir(0.28, u.beacon_geo.z));
            let ndl = dot(n, sun_dir);
            let day_lit = smoothstep(-0.18, 0.35, ndl);
            let night_col = vec3<f32>(0.014, 0.024, 0.042);
            earth_col = mix(night_col, earth_col * vec3<f32>(1.25, 1.12, 0.96), day_lit);

            // Thin Fresnel atmospheric rim
            let fresnel = pow(1.0 - max(dot(n, -rd), 0.0), 3.6);
            let atmo = mix(vec3<f32>(0.22, 0.48, 0.78), vec3<f32>(0.95, 0.65, 0.32), smoothstep(-0.1, 0.2, ndl) * 0.35);
            earth_col = earth_col + atmo * fresnel * 0.85;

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
