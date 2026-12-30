// EatsFilm — 2D HarfBuzz Typography, Pin & Subtitle Overlay Shader

struct OverlayUniforms {
    viewport: vec4<f32>, // x = width, y = height, z = 0, w = 0
};

@group(0) @binding(0) var<uniform> u: OverlayUniforms;
@group(0) @binding(1) var atlas_tex: texture_2d<f32>;
@group(0) @binding(2) var atlas_sampler: sampler;

struct VsIn {
    @location(0) pos_px: vec2<f32>,
    @location(1) uv: vec2<f32>,     // >= 0: atlas UV; < 0: solid or SDF ring
    @location(2) color: vec4<f32>,
    @location(3) mode: f32,         // 0 = solid, 1 = glyph atlas, 2 = SDF circle, 3 = SDF ring
};

struct VsOut {
    @builtin(position) clip_pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) color: vec4<f32>,
    @location(2) mode: f32,
};

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    let ndc_x = (in.pos_px.x / u.viewport.x) * 2.0 - 1.0;
    let ndc_y = 1.0 - (in.pos_px.y / u.viewport.y) * 2.0;
    out.clip_pos = vec4<f32>(ndc_x, ndc_y, 0.0, 1.0);
    out.uv = in.uv;
    out.color = in.color;
    out.mode = in.mode;
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    if (in.mode > 0.5 && in.mode < 1.5) {
        // HarfBuzz / FreeType R8 glyph atlas
        let cov = textureSampleLevel(atlas_tex, atlas_sampler, in.uv, 0.0).r;
        let a = in.color.a * cov;
        if (a <= 0.002) { discard; }
        return vec4<f32>(in.color.rgb, a);
    }
    if (in.mode >= 1.5 && in.mode < 2.5) {
        // Anti-aliased filled circle (pin core)
        let d = length(in.uv * 2.0 - vec2<f32>(1.0));
        let cov = 1.0 - smoothstep(0.78, 1.0, d);
        let a = in.color.a * cov;
        if (a <= 0.002) { discard; }
        return vec4<f32>(in.color.rgb, a);
    }
    if (in.mode >= 2.5) {
        // Anti-aliased expanding ring pulse
        let d = length(in.uv * 2.0 - vec2<f32>(1.0));
        let outer = 1.0 - smoothstep(0.86, 1.0, d);
        let inner = smoothstep(0.68, 0.82, d);
        let a = in.color.a * outer * inner;
        if (a <= 0.002) { discard; }
        return vec4<f32>(in.color.rgb, a);
    }
    return in.color;
}
