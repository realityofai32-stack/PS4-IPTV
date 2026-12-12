#include <cmath>

#include "pictogram.h"
#include "icon_shapes.h"
#include "text.h"
#include "theme.h"

using namespace c2d;

namespace ui {

    namespace {
        const float PI = 3.14159265f;
    }

    Pictogram::Pictogram(Pict kind, float size, Color color, float s)
            : RectangleShape(FloatRect(0, 0, size, size)), what(kind), unit(size / 24.0f),
              stroke(s > 0 ? s : std::max(1.75f, std::round(size / 12.0f * 4) / 4)) {
        setFillColor(theme::none());
        switch (kind) {
            case Pict::None:
                break;
            case Pict::Home:
                polyline({at(3, 11), at(12, 3.5f), at(21, 11)});
                polyline({at(5.5f, 9.5f), at(5.5f, 20.5f), at(18.5f, 20.5f), at(18.5f, 9.5f)});
                polyline({at(10, 20.5f), at(10, 15), at(14, 15), at(14, 20.5f)});
                break;
            case Pict::LiveTv:
                polyline({at(3, 7.5f), at(21, 7.5f), at(21, 20), at(3, 20)}, true);
                line(8, 3, 12, 7.5f);
                line(16, 3, 12, 7.5f);
                polyline({at(7, 14), at(9.5f, 14), at(11, 11.5f), at(13, 16.5f), at(14.5f, 14), at(17, 14)});
                break;
            case Pict::Movies:
                polyline({at(3, 4), at(21, 4), at(21, 20), at(3, 20)}, true);
                line(7.5f, 4, 7.5f, 20);
                line(16.5f, 4, 16.5f, 20);
                line(3, 12, 7.5f, 12);
                line(16.5f, 12, 21, 12);
                line(3, 8, 7.5f, 8);
                line(16.5f, 8, 21, 8);
                line(3, 16, 7.5f, 16);
                line(16.5f, 16, 21, 16);
                break;
            case Pict::Series:
                polyline({at(3, 9), at(21, 9), at(21, 21), at(3, 21)}, true);
                line(5.5f, 6, 18.5f, 6);
                line(8, 3, 16, 3);
                filled({at(10.5f, 12), at(15, 15), at(10.5f, 18)});
                break;
            case Pict::Folder:
                polyline({at(3, 5.5f), at(9.5f, 5.5f), at(11.5f, 8), at(21, 8), at(21, 19.5f), at(3, 19.5f)}, true);
                line(3, 11, 21, 11);
                break;
            case Pict::Discover:
                ring(12, 12, 9);
                filled({at(15.5f, 8.5f), at(13.2f, 13.2f), at(8.5f, 15.5f), at(10.8f, 10.8f)});
                break;
            case Pict::Search:
                ring(10.5f, 10.5f, 6.5f);
                line(15.3f, 15.3f, 20.5f, 20.5f);
                break;
            case Pict::Star:
            case Pict::StarFilled: {
                std::vector<Vector2f> pts;
                for (int i = 0; i < 10; i++) {
                    float r = i % 2 == 0 ? 9.5f : 4.3f;
                    float a = -PI / 2 + (float) i * PI / 5;
                    pts.push_back(at(12 + r * std::cos(a), 12.8f + r * std::sin(a)));
                }
                if (kind == Pict::StarFilled) {
                    filled(pts);
                } else {
                    polyline(pts, true);
                }
                break;
            }
            case Pict::Download:
                line(12, 3.5f, 12, 15);
                polyline({at(7, 10.5f), at(12, 15.5f), at(17, 10.5f)});
                line(5, 20.5f, 19, 20.5f);
                break;
            case Pict::Settings: {
                std::vector<icons::Point> g = icons::gear(12, 12, 40);   // outer radius 9.4 of the 24 units
                auto *gear = new ConvexShape(g.size());
                for (size_t i = 0; i < g.size(); i++) {
                    gear->setPoint(i, at(g[i].x, g[i].y));
                }
                gear->setFillColor(theme::none());
                gear->setOutlineThickness(stroke);
                add(gear);
                outlines.push_back(gear);
                ring(12, 12, 3.2f);
                break;
            }
            case Pict::Play:
                filled({at(7, 3.5f), at(20, 12), at(7, 20.5f)});
                break;
            case Pict::Pause:
                filled({at(6.5f, 4), at(10, 4), at(10, 20), at(6.5f, 20)});
                filled({at(14, 4), at(17.5f, 4), at(17.5f, 20), at(14, 20)});
                break;
            case Pict::Check:
                polyline({at(4.5f, 12.5f), at(9.5f, 17.5f), at(19.5f, 6.5f)});
                break;
            case Pict::ChevronRight:
                polyline({at(9, 5), at(16, 12), at(9, 19)});
                break;
            case Pict::Replay10:
            case Pict::Forward10: {
                const bool back = kind == Pict::Replay10;
                // an open circle with an arrow head at its top, "10" inside
                if (back) {
                    arc(12, 13, 8.5f, -60, 230, 22);
                    filled({at(4.2f, 3.6f), at(10.4f, 4.6f), at(5.4f, 9.6f)});
                } else {
                    arc(12, 13, 8.5f, -50, 240, 22);
                    filled({at(19.8f, 3.6f), at(13.6f, 4.6f), at(18.6f, 9.6f)});
                }
                text("10", 12, 13.4f, 8.5f);
                break;
            }
            case Pict::Audio:
                polyline({at(3, 9), at(7, 9), at(12, 4.5f), at(12, 19.5f), at(7, 15), at(3, 15)}, true);
                arc(13, 12, 4, -45, 45, 6);
                arc(13, 12, 8, -50, 50, 10);
                break;
            case Pict::Subtitles:
                polyline({at(3, 5), at(21, 5), at(21, 19), at(3, 19)}, true);
                line(6.5f, 11.5f, 10.5f, 11.5f);
                line(13, 11.5f, 17.5f, 11.5f);
                line(6.5f, 15, 15, 15);
                break;
            case Pict::Picture:
                polyline({at(3, 4), at(21, 4), at(21, 20), at(3, 20)}, true);
                polyline({at(5, 17.5f), at(9.5f, 12.5f), at(12.5f, 15.5f), at(15.5f, 11.5f), at(19, 16)});
                ring(8.5f, 8.5f, 1.6f);
                break;
            case Pict::Plus:
                line(12, 4.5f, 12, 19.5f);
                line(4.5f, 12, 19.5f, 12);
                break;
            case Pict::Trash:
                line(4, 6.5f, 20, 6.5f);
                polyline({at(9, 6.5f), at(9.5f, 3.5f), at(14.5f, 3.5f), at(15, 6.5f)});
                polyline({at(6, 6.5f), at(7, 20.5f), at(17, 20.5f), at(18, 6.5f)});
                line(10.5f, 10, 10.5f, 17);
                line(13.5f, 10, 13.5f, 17);
                break;
            case Pict::User:
                ring(12, 8, 4.2f);
                arc(12, 22, 8.5f, 200, 340, 14);
                break;
            case Pict::Restart:
                arc(12, 12.5f, 8, -230, 60, 22);
                filled({at(4.8f, 2.8f), at(10, 6.2f), at(4.4f, 9)});
                break;
            case Pict::Info:
                ring(12, 12, 9);
                line(12, 11, 12, 17);
                line(12, 7.4f, 12, 7.6f);
                break;
        }
        setColor(color);
    }

    void Pictogram::line(float x0, float y0, float x1, float y1) {
        const Vector2f a = at(x0, y0);
        const Vector2f b = at(x1, y1);
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        if (std::fabs(dx) < 0.01f || std::fabs(dy) < 0.01f) {
            // horizontal / vertical: one rectangle on whole pixels, square ends that cover the joins (the renderer
            // has no anti-aliasing: fractional edges and end dots would round to uneven blobs)
            const float w = std::max(2.0f, std::round(stroke));
            const float h2 = stroke / 2;
            float l, t, r, btm;
            if (std::fabs(dy) < 0.01f) {
                l = std::round(std::min(a.x, b.x) - h2);
                r = std::round(std::max(a.x, b.x) + h2);
                t = std::round(a.y - w / 2);
                btm = t + w;
            } else {
                t = std::round(std::min(a.y, b.y) - h2);
                btm = std::round(std::max(a.y, b.y) + h2);
                l = std::round(a.x - w / 2);
                r = l + w;
            }
            auto *rect = new RectangleShape(FloatRect(l, t, std::max(1.0f, r - l), std::max(1.0f, btm - t)));
            add(rect);
            fills.push_back(rect);
            return;
        }
        const float len = std::sqrt(dx * dx + dy * dy);
        // the stroke between the two points, then round dots on both ends: joins close without gaps or spikes
        auto *r = new RectangleShape(FloatRect(0, 0, std::max(0.5f, len), stroke));
        r->setOriginVector(0, stroke / 2);
        r->setPosition(a.x, a.y);
        r->setRotation(std::atan2(dy, dx) * 180 / PI);
        add(r);
        fills.push_back(r);
        for (const Vector2f &p: {a, b}) {
            auto *d = new CircleShape(stroke / 2);
            d->setPointCount(10);
            d->setOrigin(Origin::Center);
            d->setPosition(p.x, p.y);
            add(d);
            fills.push_back(d);
        }
    }

    void Pictogram::polyline(const std::vector<Vector2f> &p, bool closed) {
        for (size_t i = 0; i + 1 < p.size(); i++) {
            line(p[i].x / unit, p[i].y / unit, p[i + 1].x / unit, p[i + 1].y / unit);
        }
        if (closed && p.size() > 2) {
            line(p.back().x / unit, p.back().y / unit, p.front().x / unit, p.front().y / unit);
        }
    }

    void Pictogram::arc(float cx, float cy, float r, float fromDeg, float toDeg, int segments) {
        // one seamless band: quads between the inner and the outer radius share their edges (no joints to blob),
        // round caps at both ends
        const float ro = r * unit + stroke / 2;
        const float ri = r * unit - stroke / 2;
        const Vector2f c = at(cx, cy);
        auto point = [&](float deg, float rad) {
            const float a = deg * PI / 180;
            return Vector2f(c.x + rad * std::cos(a), c.y + rad * std::sin(a));
        };
        for (int i = 0; i < segments; i++) {
            const float d0 = fromDeg + (toDeg - fromDeg) * (float) i / (float) segments;
            const float d1 = fromDeg + (toDeg - fromDeg) * (float) (i + 1) / (float) segments;
            filled({point(d0, ro), point(d1, ro), point(d1, ri), point(d0, ri)});
        }
        for (float deg: {fromDeg, toDeg}) {
            auto *d = new CircleShape(stroke / 2);
            d->setPointCount(10);
            d->setOrigin(Origin::Center);
            const Vector2f p = point(deg, r * unit);
            d->setPosition(p.x, p.y);
            add(d);
            fills.push_back(d);
        }
    }

    void Pictogram::filled(const std::vector<Vector2f> &p) {
        auto *s = new ConvexShape(p.size());
        for (size_t i = 0; i < p.size(); i++) {
            s->setPoint(i, p[i]);
        }
        add(s);
        fills.push_back(s);
    }

    void Pictogram::ring(float cx, float cy, float r) {
        const float rad = r * unit - stroke / 2;
        auto *c = new CircleShape(rad);
        c->setPointCount(std::max(16, (int) std::round(rad * 1.6f)));
        c->setOrigin(Origin::Center);
        c->setPosition(cx * unit, cy * unit);
        c->setFillColor(theme::none());
        c->setOutlineThickness(stroke);
        add(c);
        outlines.push_back(c);
    }

    void Pictogram::text(const char *s, float cx, float cy, float height) {
        const unsigned size = (unsigned) std::max(8.0f, std::round(height * unit));
        auto *l = new Label(s, size, Weight::SemiBold, theme::textPrimary());
        const float box = 24 * unit;
        l->setAlign(Align::Center, box);
        l->setPosition(0, std::round(cy * unit - (float) size * 0.62f));
        (void) cx;
        add(l);
        texts.push_back(l);
    }

    void Pictogram::setColor(const Color &color) {
        for (Shape *s: fills) {
            s->setFillColor(color);
        }
        for (Shape *s: outlines) {
            s->setFillColor(theme::none());
            s->setOutlineColor(color);
        }
        for (C2DObject *t: texts) {
            static_cast<Label *>(t)->setColor(color);
        }
    }
}
