// Focus states of every focusable control (host-testable, no libcross2d). The V7 design (design-references/): exactly
// one thing on screen carries the accent ring, and it looks the same everywhere.
//
//   focused now        the accent ring (FOCUS_RING) around the control on a faintly tinted surface (secondary
//                      buttons, tabs, icons, rows); the primary button keeps its light fill and gets the ring around it.
//                      A destructive button: solid red. Posters and cards: an accent ring (ui::PosterView).
//   primary, at rest   the screen's main action: a warm off-white button with dark text (Resume, Play, Save).
//   secondary, at rest a quiet boxed surface with a 1 px edge, primary text.
//   tabs, at rest      the top navigation's sections: icon and label only, secondary text; the section the page
//                      belongs to is strong, with an accent icon and underline (NG16-FIX1: no boxes). Seasons / filters:
//                      text only, the selected one strong with an accent underline.
// Theme colours: ui/focus_colors.h maps each state to a token (ui/widgets.cpp Button, ui/components.cpp Chip / NavTab /
// IconButton / RowFrame).

#ifndef PS4IPTV_UI_FOCUS_STYLE_H
#define PS4IPTV_UI_FOCUS_STYLE_H

namespace ui {
    namespace focus {

        enum class Role {
            Primary,     // button: the screen's main action (Play / Resume / Save)
            Secondary,   // button: any other action
            Danger,      // button: a destructive action
            Chip,        // seasons, filters (rest: text only)
            NavTab,      // the top navigation's sections (rest: icon and label only)
            Icon,        // round icon buttons (rest: the icon only)
            Row,         // list rows (ui::RowFrame)
            // NG22: Home's hero buttons as V7 Player v0.5.0 drew them (the user's choice): pills, the main action
            // faintly tinted at rest and filled with the accent when focused, a ring outside with a dark gap
            HeroPrimary,
            HeroSecondary
        };

        enum class Fill {
            None,
            Surface,
            SurfaceElevated,
            CardHover,
            Accent,          // small accent fills only (a badge, a toggle): no focused control is accent-filled
            AccentMuted,     // the faint tint: a focused / selected tab, a focused secondary button
            FocusTint,       // a focused row's accent-tinted surface (theme::focus)
            Light,           // the primary button at rest
            LightFocus,      // the primary button focused (with the ring)
            DangerSurface,
            Danger           // a focused destructive button
        };

        enum class Text {
            Primary,
            Secondary,
            Strong,
            OnAccent,
            OnLight,         // dark text on the light primary button
            OnDanger,
            Muted
        };

        enum class Edge {
            None,
            Accent,          // focused: a row's left edge
            Muted,           // selected row: a quiet edge in the accent's dark tint
            Underline        // a selected tab: a thin accent line under its text
        };

        struct Look {
            Fill fill = Fill::None;
            Text text = Text::Primary;
            Edge edge = Edge::None;      // a row's left edge / a selected tab's underline
            bool ring = false;           // the accent ring around the control: the focused one only
            bool frame = false;          // the quiet 1 px edge of a boxed control at rest
            bool strong = false;         // the focus treatment: true only for the focused control
        };

        inline Look look(Role role, bool focused, bool selected = false, bool enabled = true) {
            Look l;
            if (!enabled) {
                l.fill = role == Role::Chip || role == Role::Icon || role == Role::Row ? Fill::None : Fill::Surface;
                l.text = Text::Muted;
                return l;
            }
            l.strong = focused;
            l.ring = focused && role != Role::Danger;
            switch (role) {
                case Role::Primary:
                    l.fill = focused ? Fill::LightFocus : Fill::Light;
                    l.text = Text::OnLight;
                    break;
                case Role::Secondary:
                    l.fill = focused ? Fill::AccentMuted : Fill::SurfaceElevated;
                    l.text = focused ? Text::Strong : Text::Primary;
                    l.frame = !focused;
                    break;
                case Role::Danger:
                    l.fill = focused ? Fill::Danger : Fill::DangerSurface;
                    l.text = focused ? Text::OnDanger : Text::Primary;
                    break;
                case Role::Chip:
                    l.fill = focused ? Fill::AccentMuted : Fill::None;
                    l.text = focused || selected ? Text::Strong : Text::Secondary;
                    l.edge = selected ? Edge::Underline : Edge::None;
                    break;
                case Role::NavTab:
                    // NG16-FIX1: no box at rest; focus is a soft tint, the page you are on an accent underline
                    l.fill = focused ? Fill::AccentMuted : Fill::None;
                    l.text = focused || selected ? Text::Strong : Text::Secondary;
                    l.edge = selected ? Edge::Underline : Edge::None;
                    l.frame = false;
                    break;
                case Role::Icon:
                    l.fill = focused ? Fill::AccentMuted : Fill::None;
                    l.text = focused ? Text::Strong : Text::Secondary;
                    break;
                case Role::Row:
                    l.fill = focused ? Fill::FocusTint : Fill::None;
                    l.text = focused ? Text::Strong : Text::Primary;
                    l.edge = focused ? Edge::Accent : selected ? Edge::Muted : Edge::None;
                    break;
                case Role::HeroPrimary:   // v0.5.0 (ui/focus_style.h Role::Primary there)
                    l.fill = focused ? Fill::Accent : Fill::AccentMuted;
                    l.text = focused ? Text::OnAccent : Text::Strong;
                    break;
                case Role::HeroSecondary:   // v0.5.0 (Role::Secondary there)
                    l.fill = focused ? Fill::CardHover : Fill::SurfaceElevated;
                    l.text = focused ? Text::Strong : Text::Primary;
                    break;
            }
            return l;
        }
    }
}

#endif // PS4IPTV_UI_FOCUS_STYLE_H
