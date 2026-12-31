// EatsFilm — HDR Selective Bloom, Tilt-Shift Focus Blur, ACES Filmic Grade, Vignette & Film Grain (STYLE.md §2 & §5)

struct PostFxUniforms {
    params: vec4<f32>, // x = inv_w, y = inv_h, z = time_sec, w = bloom_strength
    tilt: vec4<f32>,   // x = tilt_shift (0..1), y = focus_y, z = globe_blend (0..1), w = unused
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
    let px = vec2<f32>(u.params.x, u.params.y);
    let globe_fade = 1.0 - smoothstep(0.05, 0.45, u.tilt.z);
    let tilt_strength = u.tilt.x * globe_fade;

    var base = textureSample(hdr_tex, linear_sampler, in.uv).rgb;

    // Optional single-pass Tilt-Shift depth blur focusing on the center viewpoint
    if (tilt_strength > 0.005) {
        let dy = in.uv.y - u.tilt.y;
        let band_dist = select(abs(dy) * 1.15, abs(dy) * 1.45, dy < 0.0);
        let radial_dist = length((in.uv - vec2<f32>(0.5, u.tilt.y)) * vec2<f32>(0.55, 1.0));
        let focus_dist = mix(band_dist, radial_dist, 0.35);
        let coc = smoothstep(0.16, 0.62, focus_dist) * tilt_strength;

        if (coc > 0.002) {
            let res_scale = max(0.75, (1.0 / max(px.y, 1e-5)) / 1080.0);
            let max_radius = 6.5 * res_scale * coc;

            var acc = base;
            var wsum = 1.0;
            let rot = film_grain(in.uv, 0.0) * 6.2831853;
            let golden = 2.39996323;
            for (var i: i32 = 1; i <= 8; i = i + 1) {
                let fi = f32(i);
                let r = sqrt(fi / 8.0) * max_radius;
                let ang = fi * golden + rot;
                let off = vec2<f32>(cos(ang), sin(ang)) * r * px;
                acc = acc + textureSampleLevel(hdr_tex, linear_sampler, clamp(in.uv + off, vec2<f32>(0.001), vec2<f32>(0.999)), 0.0).rgb;
                wsum = wsum + 1.0;
            }
            base = acc / wsum;
        }
    }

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
