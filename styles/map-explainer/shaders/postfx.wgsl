// EatsFilm — HDR Selective Bloom, ACES Filmic Grade, Vignette & Film Grain (STYLE.md §2 & §5)

struct PostFxUniforms {
    params: vec4<f32>, // x = inv_w, y = inv_h, z = time_sec, w = bloom_strength
};

@group(0) @binding(0) var<uniform> u: PostFxUniforms;
@group(0) @binding(1) var hdr_tex: texture_2d<f32>;
@group(0) @binding(2) var linear_sampler: sampler;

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
    out.uv = vec2<f32>(p[vid].x * 0.5 + 0.5, 0.5 - p[vid].y * 0.5);
    return out;
}

fn bloom_sample(uv: vec2<f32>) -> vec3<f32> {
    let c = textureSample(hdr_tex, linear_sampler, uv).rgb;
    let peak = max(c.r, max(c.g, c.b));
    let soft = max(0.0, peak - 0.92);
    return c * (soft / max(peak, 0.001));
}

fn aces_tonemap(x: vec3<f32>) -> vec3<f32> {
    let a = 2.51;
    let b = 0.03;
    let c = 2.43;
    let d = 0.59;
    let e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), vec3<f32>(0.0), vec3<f32>(1.0));
}

fn film_grain(uv: vec2<f32>, t: f32) -> f32 {
    let seed = dot(uv * 1024.0, vec2<f32>(12.9898, 78.233)) + fract(t * 17.31) * 437.545;
    return fract(sin(seed) * 43758.5453) - 0.5;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let base = textureSample(hdr_tex, linear_sampler, in.uv).rgb;
    let px = vec2<f32>(u.params.x, u.params.y);

    // Wide dual-ring selective bloom (only HDR glowing ribbons/beacons > 0.92 bloom)
    var bloom = bloom_sample(in.uv) * 0.22;
    let r1 = px * 4.0;
    let r2 = px * 11.0;
    bloom = bloom + (
        bloom_sample(in.uv + vec2<f32>( r1.x,  0.0)) +
        bloom_sample(in.uv + vec2<f32>(-r1.x,  0.0)) +
        bloom_sample(in.uv + vec2<f32>( 0.0,  r1.y)) +
        bloom_sample(in.uv + vec2<f32>( 0.0, -r1.y)) +
        bloom_sample(in.uv + vec2<f32>( r1.x,  r1.y)) +
        bloom_sample(in.uv + vec2<f32>(-r1.x,  r1.y)) +
        bloom_sample(in.uv + vec2<f32>( r1.x, -r1.y)) +
        bloom_sample(in.uv + vec2<f32>(-r1.x, -r1.y))
    ) * 0.065;

    bloom = bloom + (
        bloom_sample(in.uv + vec2<f32>( r2.x,  0.0)) +
        bloom_sample(in.uv + vec2<f32>(-r2.x,  0.0)) +
        bloom_sample(in.uv + vec2<f32>( 0.0,  r2.y)) +
        bloom_sample(in.uv + vec2<f32>( 0.0, -r2.y))
    ) * 0.055;

    var col = base + bloom * u.params.w;

    // ACES filmic tone map
    col = aces_tonemap(col);

    // Subtle warm documentary vignette
    let centered = in.uv - vec2<f32>(0.5, 0.5);
    let vig = 1.0 - dot(centered, centered) * 0.42;
    col = col * clamp(vig, 0.65, 1.0);

    // Light organic film grain (STYLE.md §5)
    col = clamp(col + vec3<f32>(film_grain(in.uv, u.params.z) * 0.014), vec3<f32>(0.0), vec3<f32>(1.0));
    return vec4<f32>(col, 1.0);
}
