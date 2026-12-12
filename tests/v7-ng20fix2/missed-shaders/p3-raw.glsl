#version 100
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump sampler2D;
#define tex1D texture1D
#define tex3D texture3D
#define texture texture2D
#define LUT_POS(x, lut_size) mix(0.5 / (lut_size), 1.0 - 0.5 / (lut_size), (x))
varying vec2 texcoord0;
varying vec2 texcoord1;
varying vec2 texcoord2;
uniform mat3 colormatrix;
uniform vec3 colormatrix_c;
uniform vec3 src_luma;
uniform vec3 dst_luma;
uniform mat3 cms_matrix;
uniform sampler2D texture0;
uniform vec2 texture_size0;
uniform mat2 texture_rot0;
uniform vec2 texture_off0;
uniform vec2 pixel_size0;
uniform sampler2D texture1;
uniform vec2 texture_size1;
uniform mat2 texture_rot1;
uniform vec2 texture_off1;
uniform vec2 pixel_size1;
uniform sampler2D texture2;
uniform vec2 texture_size2;
uniform mat2 texture_rot2;
uniform vec2 texture_off2;
uniform vec2 pixel_size2;
void main() {
vec4 color = vec4(0.0, 0.0, 0.0, 1.0);
color.r = 1.000000 * vec4(texture(texture0, texcoord0)).r;
color.g = 1.000000 * vec4(texture(texture1, texcoord1)).r;
color.b = 1.000000 * vec4(texture(texture2, texcoord2)).r;
color = color.rgbr;
color.rgb = mat3(colormatrix) * color.rgb + colormatrix_c;
color.a = 1.0;
// color mapping
// linearize
color.rgb = clamp(color.rgb, 0.0, 1.0);
color.rgb = pow(color.rgb, vec3(2.4));
color.rgb *= vec3(1.0/1.000000);
color.rgb *= vec3(1.000000);
color.rgb = cms_matrix * color.rgb;
float cmin = min(min(color.r, color.g), color.b);
if (cmin < 0.0) { float luma = dot(dst_luma, color.rgb); float coeff = cmin / (cmin - luma); color.rgb = mix(color.rgb, vec3(luma), coeff); }
float cmax = 1.0/1.000000 * max(max(color.r, color.g), color.b);
if (cmax > 1.0) color.rgb /= cmax;
color.rgb *= vec3(1.000000);
// delinearize
color.rgb = clamp(color.rgb, 0.0, 1.0);
color.rgb *= vec3(1.000000);
color.rgb = pow(color.rgb, vec3(1.0/2.4));
gl_FragColor = color;
}
