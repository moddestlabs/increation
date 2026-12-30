// EatsFilm — 3D Map Explainer Glowing Route & Cased Border Ribbon Shader (STYLE.md §2–§3)

struct RibbonUniforms {
    view_proj: mat4x4<f32>,
    camera_pos_km: vec4<f32>, // xyz = camera pos in km, w = time_sec
    color: vec4<f32>,         // rgb = base glow color (#FFA63D), a = opacity
    core_color: vec4<f32>,    // rgb = hot core color (#FFC36B), a = reveal_progress (0..1)
    params: vec4<f32>,        // x = half_width_km, y = is_casing (0/1), z = is_dashed (0/1), w = pulse_speed
};

@group(0) @binding(0) var<uniform> u: RibbonUniforms;

struct VsIn {
    @location(0) pos_km: vec3<f32>,
    @location(1) side_dir: vec3<f32>, // Unit horizontal perpendicular vector * (-1 or +1)
    @location(2) uv: vec2<f32>,       // x = normalized arc s (0..1), y = across (-1..+1)
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    let dist_km = length(u.camera_pos_km.xyz - in.pos_km);
    // Screen-space minimum width clamp (STYLE.md §2): stays >= ~2.5px from orbit, true width up close
    let min_km = dist_km * 0.0022;
    let base_hw = max(u.params.x, min_km);
    let hw = select(base_hw, base_hw * 1.65, u.params.y > 0.5);

    let world = in.pos_km + in.side_dir * hw;
    out.clip_pos = u.view_proj * vec4<f32>(world, 1.0);
    out.uv = in.uv;
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let s = in.uv.x;
    let v = abs(in.uv.y); // 0 = center, 1 = edge
    let reveal = u.core_color.a;
    if (s > reveal || reveal <= 0.001) {
        discard;
    }

    // Soft feathered reveal tip
    let tip_fade = smoothstep(reveal, max(0.0, reveal - 0.015), s);

    // Optional dashed border mode (e.g. ancient Decapolis / Gentile territory boundary)
    var dash_mask: f32 = 1.0;
    if (u.params.z > 0.5) {
        let phase = fract(s * 28.0);
        dash_mask = smoothstep(0.0, 0.08, phase) * (1.0 - smoothstep(0.52, 0.60, phase));
    }

    // Dark normal-blended casing underneath bright land routes
    if (u.params.y > 0.5) {
        let edge = 1.0 - smoothstep(0.65, 1.0, v);
        let a = 0.62 * edge * tip_fade * dash_mask * u.color.a;
        return vec4<f32>(0.08, 0.06, 0.045, a);
    }

    // Additive glowing ribbon: hot core + soft amber halo + flowing directional pulses + bright traveling head
    let core = exp(-v * v * 9.0);
    let halo = exp(-v * v * 2.2) * 0.65;
    let pulse = 0.78 + 0.32 * sin((s * 18.0 - u.camera_pos_km.w * u.params.w * 6.28318));
    let head = exp(-pow((reveal - s) / 0.035, 2.0)) * select(1.4, 0.0, reveal >= 0.995);

    let rgb = u.color.rgb * (halo * pulse) + u.core_color.rgb * (core * 1.15 + head);
    let alpha = clamp((core + halo) * tip_fade * dash_mask * u.color.a, 0.0, 1.0);
    return vec4<f32>(rgb * tip_fade * dash_mask * u.color.a, alpha);
}
