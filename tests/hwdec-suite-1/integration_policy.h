/* SPDX-License-Identifier: GPL-3.0-only
 * Production preparation only. Nothing in stable V7 calls this API.
 * Default-off selection and packet/clock ownership are host-testable.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct {unsigned codec,profile,level,width,height,fps,refs,depth,progressive,chroma,color_matrix,transfer,primaries,full_range;} IpStream;
typedef struct {IpStream stream;unsigned firmware,pro,pixel_correct,native_decoded,renderer_correct,clean_shutdown,sessions,renderer_backend,integration_validated;uint64_t frames,elapsed_us;} IpEvidence;
enum {IP_SOFTWARE,IP_HARDWARE,IP_WAIT_IDR};
enum {IP_DISABLED,IP_UNVERIFIED,IP_ACCEPTED,IP_NATIVE_ERROR,IP_DISCONTINUITY};
typedef struct {unsigned decoder,reason,clock_epoch;int retain_packet,release_gpu_after_fence;} IpState;
enum {IP_RENDERER_UNKNOWN,IP_RENDERER_PIGLET_CPU,IP_RENDERER_OPENGNM};
int ip_select(int,const IpStream*,unsigned,unsigned,unsigned,const IpEvidence*,size_t);
void ip_start(IpState*,int);
/* au_consumed: -1 unknown, 0 proven unconsumed, 1 consumed.
 * Never derive this from Videodec2 FrameBuffer.isAccepted: that bit transfers
 * OUTPUT BUFFER ownership and says nothing about input-packet consumption. */
void ip_native_failure(IpState*,int au_consumed,int gpu_inflight);
void ip_discontinuity(IpState*);
void ip_keyframe(IpState*);
int64_t ip_pts33(uint64_t,int64_t*);
