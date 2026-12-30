// EatsFilm — GPU Soft Low-Sun Shadow Baker (STYLE.md §2)
// Marches each heightfield texel toward a ~20° sun, widening the penumbra with distance
// to the occluder so mountains stand up cleanly with zero shadow-map shimmer.

struct BakeUniforms {
    width: u32,
    height: u32,
    meters_per_texel_x: f32,
    meters_per_texel_y: f32,
    sun_dir_x: f32,        // Unit horizontal direction toward sun (+X = East)
    sun_dir_y: f32,        // Unit horizontal direction toward sun (+Y = South in image space)
    sun_tan_elev: f32,     // tan(sun_elevation_rad)
    exaggeration: f32,     // Vertical exaggeration (e.g. 3.0)
};

@group(0) @binding(0) var<uniform> u: BakeUniforms;
@group(0) @binding(1) var<storage, read> height_buf: array<f32>;
@group(0) @binding(2) var<storage, read_write> shadow_buf: array<f32>;

fn sample_height(ix: i32, iy: i32) -> f32 {
    let cx = clamp(ix, 0, i32(u.width) - 1);
    let cy = clamp(iy, 0, i32(u.height) - 1);
    return height_buf[u32(cy) * u.width + u32(cx)] * u.exaggeration;
}

@compute @workgroup_size(8, 8, 1)
fn cs_bake_shadows(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }

    let base_h = sample_height(i32(gid.x), i32(gid.y));
    let avg_m_per_px = 0.5 * (u.meters_per_texel_x + u.meters_per_texel_y);

    // Penumbra softness factor (larger = softer shadows widening with distance)
    let k_soft = 5.5;
    var vis: f32 = 1.0;

    // March up to 160 texels toward the sun with gently accelerating step size
    var dist_px: f32 = 1.5;
    for (var step: u32 = 0u; step < 128u; step = step + 1u) {
        let sx = f32(gid.x) + u.sun_dir_x * dist_px;
        let sy = f32(gid.y) + u.sun_dir_y * dist_px;
        if (sx < 0.0 || sy < 0.0 || sx >= f32(u.width - 1u) || sy >= f32(u.height - 1u)) {
            break;
        }

        let occ_h = sample_height(i32(round(sx)), i32(round(sy)));
        let ray_h = base_h + dist_px * avg_m_per_px * u.sun_tan_elev;
        let delta = occ_h - ray_h;
        if (delta > 0.0) {
            let penumbra = clamp(1.0 - (delta * k_soft) / (dist_px * avg_m_per_px + 250.0), 0.0, 1.0);
            vis = min(vis, penumbra);
            if (vis <= 0.02) {
                vis = 0.02;
                break;
            }
        }
        dist_px = dist_px + mix(1.0, 3.0, f32(step) / 128.0);
    }

    shadow_buf[gid.y * u.width + gid.x] = vis;
}
