#include <algorithm>
#include <cmath>

#include "hero_art.h"

namespace images {
    namespace hero {

        bool usableBackdrop(int w, int h) {
            return w >= BACKDROP_MIN_W && h >= BACKDROP_MIN_H && (float) w >= (float) h * BACKDROP_MIN_ASPECT;
        }

        Showcase showcase(int texW, int texH) {
            Showcase s;
            if (texW <= 0 || texH <= 0 || (float) texH < SHOWCASE_MIN_H) {
                return s;
            }
            float scale = std::min({1.0f, SHOWCASE_H / (float) texH, SHOWCASE_MAX_W / (float) texW});
            s.w = std::round((float) texW * scale);
            s.h = std::round((float) texH * scale);
            s.scale = scale;
            s.x = SHOWCASE_RIGHT - s.w;
            s.y = std::round(SHOWCASE_CENTER_Y - s.h / 2);
            s.shown = true;
            return s;
        }

        float coverScale(int texW, int texH, float boxW, float boxH) {
            if (texW <= 0 || texH <= 0) {
                return 0;
            }
            return std::max(boxW / (float) texW, boxH / (float) texH);
        }


        Plan plan(const Inputs &in) {
            Plan p;
            p.backdropUsable = in.backdropKnown && !in.backdropFailed && in.backdropLoaded
                               && usableBackdrop(in.backdropW, in.backdropH);
            p.wantBackdrop = in.backdropKnown && !in.backdropFailed && (!in.backdropLoaded || p.backdropUsable);
            const bool cover = in.coverKnown && !in.coverFailed;
            const bool poster = in.posterKnown && !in.posterFailed;
            const bool showcaseWanted = !p.backdropUsable && !p.wantBackdrop;
            p.wantCover = showcaseWanted && cover;
            p.wantPoster = showcaseWanted && !cover && poster;
            if (p.backdropUsable) {
                p.show = Show::Backdrop;
            } else if (cover && in.coverLoaded) {
                p.show = Show::Cover;
            } else if (poster && in.posterLoaded) {
                p.show = Show::Poster;   // also while the detail cover / a backdrop loads, when it is in memory
            }
            return p;
        }
    }
}
