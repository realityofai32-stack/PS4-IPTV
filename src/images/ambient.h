// The edge light around a framed poster (host-testable; drawn by ui::AmbientLight).
//
// History: a colour field, a tinted glow (v7-ux-6, HW2) and NG1's wide, faint ellipse all read as fog on the TV: they
// were brightest in the middle and faded over hundreds of pixels. This one is not a field behind the poster but a thin
// light along its outline:
//   shape      follows the poster's rounded outline; brightest at the edge and gone REACH pixels away. Nothing is
//              drawn further out, and the texture's own border is fully transparent.
//   colour     each side takes the colours of the artwork beside it, smoothed along the edge, so a poster that is
//              orange on the left and blue on the right is lit that way
//   strength   at most MAX_ALPHA; pale artwork gets less (no white cloud), black artwork none
//   depth      a soft shadow a little lower, in the same texture
//   contours   the few steps of such a short fade are spread by a small noise

#ifndef PS4IPTV_IMAGES_AMBIENT_H
#define PS4IPTV_IMAGES_AMBIENT_H

#include <cstdint>

#include "image_decode.h"

namespace images {
    namespace ambient {

        constexpr int REACH = 22;             // pixels from the poster's edge
        constexpr int SHADOW_DROP = 8;        // the shadow is this much lower
        constexpr int MARGIN = REACH + SHADOW_DROP + 2;   // the texture around the poster, on every side
        constexpr float MAX_ALPHA = 0.26f;    // at the edge
        constexpr float PALE_CUT = 0.6f;      // how much of it pale artwork loses
        constexpr float SHADOW_ALPHA = 0.45f;

        struct Tint {
            float r = 0, g = 0, b = 0;
            float strength = 0;               // 0 (black artwork) .. 1
        };

        // an artwork colour as light: mid brightness, a little more saturated (pale ones less), its strength
        Tint tint(const Average &c);

        // the light's share of its edge strength at a distance from the outline (0 edge .. REACH)
        float falloff(float distance);

        // the picture (w + 2 MARGIN) x (h + 2 MARGIN), RGBA with straight alpha, for a w x h poster with rounded
        // corners, placed at (MARGIN, MARGIN); transparent where the poster covers it. false: nothing to draw.
        bool edgeLight(const EdgeColors &colors, int w, int h, int radius, uint8_t *pixels, int pitch);
    }
}

#endif // PS4IPTV_IMAGES_AMBIENT_H
