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
color.rgb = mix(vec3(4.0) * color.rgb * color.rgb,
                exp((color.rgb - vec3(0.559911)) * vec3(1.0/0.178833)) + vec3(0.284669),
                vec3(lessThan(vec3(0.5), color.rgb)));
color.rgb *= vec3(1.0/3.179550);
color.rgb *= vec3(1.0/3.774119);
color.rgb *= vec3(3.774119);
// apply ootf
color.rgb *= vec3(1.000749 * pow(dot(src_luma, color.rgb), 0.200000));
// HDR tone mapping
int sig_idx = 0;
if (color[1] > color[sig_idx]) sig_idx = 1;
if (color[2] > color[sig_idx]) sig_idx = 2;
float sig_max = color[sig_idx];
float sig_peak = 4.926108;
float sig_avg = 0.250000;
vec3 sig = min(color.rgb, sig_peak);
float sig_orig = sig[sig_idx];
float slope = min(1.000000, 0.250000 / sig_avg);
sig *= slope;
sig_peak *= slope;
vec4 sig_pq = vec4(sig.rgb, sig_peak);                           
sig_pq *= vec4(1.0/49.261084);                                          
sig_pq = pow(sig_pq, vec4(0.159302));                                  
sig_pq = (vec4(0.835938) + vec4(18.851562) * sig_pq)                          
          / (vec4(1.0) + vec4(18.687500) * sig_pq);                     
sig_pq = pow(sig_pq, vec4(78.843750));                                  
float scale = 1.0 / sig_pq.a;                                    
sig_pq.rgb *= vec3(scale);                                       
float maxLum = 0.580690 * scale;                                       
float ks = 1.5 * maxLum - 0.5;                                   
vec3 tb = (sig_pq.rgb - vec3(ks)) / vec3(1.0 - ks);              
vec3 tb2 = tb * tb;                                              
vec3 tb3 = tb2 * tb;                                             
vec3 pb = (2.0 * tb3 - 3.0 * tb2 + vec3(1.0)) * vec3(ks) +       
          (tb3 - 2.0 * tb2 + tb) * vec3(1.0 - ks) +              
          (-2.0 * tb3 + 3.0 * tb2) * vec3(maxLum);               
sig = mix(pb, sig_pq.rgb, vec3(lessThan(sig_pq.rgb, vec3(ks))));   
sig *= vec3(sig_pq.a);                                           
sig = pow(sig, vec3(1.0/78.843750));                                    
sig = max(sig - vec3(0.835938), 0.0) /                                 
          (vec3(18.851562) - vec3(18.687500) * sig);                           
sig = pow(sig, vec3(1.0/0.159302));                                    
sig *= vec3(49.261084);                                                 
vec3 sig_lin = color.rgb * (sig[sig_idx] / sig_orig);
float coeff = max(sig[sig_idx] - 0.180000, 1e-6) /               max(sig[sig_idx], 1.0);
coeff = 0.750000 * pow(coeff, 1.500000);
color.rgb = mix(sig_lin, 1.000000 * sig, coeff);
color.rgb = cms_matrix * color.rgb;
float cmin = min(min(color.r, color.g), color.b);
if (cmin < 0.0) { float luma = dot(dst_luma, color.rgb); float coeff = cmin / (cmin - luma); color.rgb = mix(color.rgb, vec3(luma), coeff); }
float cmax = 1.0/1.000000 * max(max(color.r, color.g), color.b);
if (cmax > 1.0) color.rgb /= cmax;
color.rgb *= vec3(1.000000);
// delinearize
color.rgb = clamp(color.rgb, 0.0, 1.0);
color.rgb *= vec3(1.000000);
color.rgb = pow(color.rgb, vec3(1.0/2.2));
gl_FragColor = color;
}
