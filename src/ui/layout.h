// V7 Player UI v2 layout: the measured 1920 x 1080 geometry of every reconstructed screen in one place.
//
// docs/v7-ui-v2-layouts.md explains each block; tests/host/test_layout.cpp checks the invariants (inside the
// TV-safe area, no overlaps, the grids and rails add up to their widths, four episode rows fit). Screens read these
// values instead of scattering literals through their render code. Plain constants only: no libcross2d types,
// so the host tests compile this header as it is.

#ifndef PS4IPTV_UI_LAYOUT_H
#define PS4IPTV_UI_LAYOUT_H

namespace layout {

    // ---------------------------------------------------------------- frame
    constexpr float SCREEN_W = 1920;
    constexpr float SCREEN_H = 1080;
    constexpr float SAFE_X = 96;                    // ~5% horizontal TV-safe margin (left and right)
    constexpr float SAFE_Y = 54;                    // ~5% vertical TV-safe margin (top and bottom)
    constexpr float SAFE_RIGHT = SCREEN_W - SAFE_X;  // 1824
    constexpr float SAFE_BOTTOM = SCREEN_H - SAFE_Y; // 1026
    constexpr float CONTENT_W = SAFE_RIGHT - SAFE_X; // 1728

    // controller hints: one line at the bottom of the safe area
    constexpr float HINTS_H = 40;
    constexpr float HINTS_Y = SAFE_BOTTOM - HINTS_H;   // 986
    constexpr float CONTENT_BOTTOM = HINTS_Y - 26;     // 960: the lowest content edge above the hints
    constexpr float HINTS_RULE_Y = HINTS_Y - 14;       // 972: the hairline above the hints (V7 design)

    // contextual header of sub-pages: [V7] Title   context ......... status
    // V7 design: every page of the app carries the navigation (layout::home NAV_Y..HAIRLINE_Y); under its hairline a
    // page line says where the page is: "All movies   64 movies · Provider order ........ status"
    constexpr float HEADER_Y = 156;                    // top of the page line's 34 px title
    constexpr float HEADER_MARK_H = 30;                // (unused by the V7 design: the navigation carries the symbol)
    constexpr float HEADER_CONTEXT_GAP = 28;           // title -> context text
    constexpr float CONTENT_TOP = 220;                 // first content row under the page line
    constexpr float DETAIL_TOP = 172;                  // detail pages: no page line, the content starts under the hairline

    // scrolling pages (Home, catalogs): content slides under an eased fade and a solid band behind the hints
    constexpr float BOTTOM_FADE_Y = 944;
    constexpr float BOTTOM_SOLID_Y = 968;

    // ---------------------------------------------------------------- left rails (catalogs, Live TV, Settings)
    constexpr float RAIL_X = SAFE_X;
    constexpr float RAIL_W = 330;
    constexpr float RAIL_GAP = 36;                     // rail -> main column
    constexpr float MAIN_X = RAIL_X + RAIL_W + RAIL_GAP;   // 462
    constexpr float RAIL_ROW_H = 52;
    constexpr float RAIL_ROW_GAP = 4;

    // list rows (separators on the background; only the focused row gets a surface)
    constexpr float ROW_EDGE_W = 4;                    // accent edge of the focused / selected row
    constexpr float ROW_PAD = 20;                      // text inset inside a row

    // ---------------------------------------------------------------- Discover
    // the focused title's text, then whole shelves of large posters: the active shelf in full, the next one's top
    // below it, and each shelf's 7th poster running off the right edge of the screen
    namespace discover {
        constexpr float TITLE_Y = 156, META_Y = 240;
        constexpr float PANEL_Y = 290, PANEL_BLEED = 12;        // room for the focus ring left of SAFE_X
        constexpr float PANEL_BOTTOM = HINTS_RULE_Y - 2;        // the shelves end at the hints' hairline
        constexpr float POSTER_W = 236, POSTER_H = 354, GAP = 26;
        constexpr float POSTER_TOP = 62;                        // shelf heading -> its posters
        constexpr float SHELF_PITCH = POSTER_TOP + POSTER_H + 40;
        constexpr int COLUMNS = 6, SLOTS = COLUMNS + 2, SHELVES = 3;
    }

    // ---------------------------------------------------------------- Home
    namespace home {
        // the V7 design's navigation (design-references/movie-details.webp): boxed tabs 42..108, a hairline at 136
        constexpr float NAV_Y = 42;
        constexpr float NAV_H = 66;                    // 42..108
        constexpr float HAIRLINE_Y = 136;
        constexpr float BRAND_MARK_H = 34;
        constexpr float BRAND_RULE_GAP = 18;           // V7 symbol -> short rule -> first tab
        constexpr float TAB_H = 52;                    // NG16-FIX1: the focus pill
        constexpr float TAB_PAD = 18;                  // NG16-FIX1: no boxes: the padding is the focus tint's
        constexpr float TAB_PAD_EXTRA = 0;
        constexpr float TAB_GAP = 8;
        constexpr float NAV_ICON = 24;                 // a tab's line icon
        constexpr float NAV_ICON_GAP = 12;
        constexpr float ICON = 48;                     // Favorites, Downloads, Settings
        constexpr float ICON_GAP = 14;
        constexpr float ACTIONS_RULE_GAP = 22;         // Search -> short rule -> the icons
        constexpr float CLOCK_W = 130;                 // reserved right of the icons ("23:59" at 26 px ~ 70 px)
        constexpr float NAV_BAND_H = 137;              // solid band under the navigation once the page scrolled
        constexpr float NAV_FADE_H = 48;

        // hero: one composition over a full-bleed poster layer
        constexpr float BACKDROP_X = 600;
        constexpr float BACKDROP_H = 800;
        constexpr float BACKDROP_FADE_LEFT = 720;      // 600..1320: background -> image (darker behind the text)
        constexpr float BACKDROP_FADE_BOTTOM = 300;    // 500..800: image -> background
        constexpr float BACKDROP_FADE_TOP = 240;       // darker under the navigation
        constexpr float TEXT_X = SAFE_X;
        constexpr float TEXT_W = 1000;
        constexpr float PLOT_W = 860;
        // hero poster fallback (v3.1, no landscape backdrop): decorative art, quality first. The v3 capture drew the
        // poster >= 1.47x its texture and it read as soft on the TV; now it is never enlarged past
        // HERO_POSTER_MAX_UPSCALE: a 512 x 768 texture fills the box height at 1.04x, a 400 x 600 one is drawn 750
        // tall, a 300 x 450 one 562 tall - black space instead of a blow-up. Under HERO_POSTER_MIN_H nothing is drawn.
        // Its own dimmed average colour fills the box behind / right of it and fades out before the text column.
        // v7-ux-6 hero artwork (images/hero_art.h): a real backdrop brighter than on detail pages (~42 % instead of
        // ~24 %: 190 / 255 x (1 - 110 / 255)); the showcase poster (sharp, framed, rounded corners like the poster
        // tiles) at 240 / 255 brightness on a soft shadow
        constexpr int HERO_BACKDROP_TINT = 190;
        constexpr int HERO_BACKDROP_SHADE = 110;
        constexpr int SHOWCASE_TINT = 240;
        constexpr float SHOWCASE_RADIUS = 12;
        constexpr float HERO_POSTER_SCALE = 1.0f;          // wanted height / BACKDROP_H (v3: 1.1)
        constexpr float HERO_POSTER_MAX_UPSCALE = 1.25f;
        constexpr float HERO_POSTER_MAX_W = 560;           // square / wide images used as posters
        constexpr float HERO_POSTER_MIN_H = 400;
        constexpr float HERO_POSTER_BLEED = 40;            // cropped at the screen's right edge
        constexpr float HERO_POSTER_LEFT_FADE = 0.5f;      // x its visible width
        constexpr float HERO_POSTER_BOTTOM_FADE = 0.3f;    // x its height (a short poster has no hard bottom edge)
        constexpr float HERO_WASH_LENGTH = 420;            // the colour field's fade left of the poster
        constexpr float HERO_TEXT_RIGHT = TEXT_X + TEXT_W; // 1096: the field never reaches the text column
        // the text stack is anchored on the buttons and grows upwards (design-references/home.webp): eyebrow, title,
        // episode line, then the time row and the progress over the buttons
        constexpr float BUTTONS_Y = 540;               // NG16-FIX1: 16 px up for the larger Continue Watching art
        // NG22: the hero buttons of V7 Player v0.5.0 (the user's choice over NG16's boxed ones): 76 px pills of fixed
        // widths (a longer caption still widens one), 24 px apart (ui::Button::setHero)
        constexpr float BUTTON_H = 76;
        constexpr float RESUME_W = 360;
        constexpr float SECONDARY_W = 250;
        constexpr float BUTTON_GAP = 24;
        constexpr float PROGRESS_W = 640;
        constexpr float PROGRESS_H = 4;
        constexpr float PROGRESS_TO_BUTTONS = 42;      // bar top -> buttons top
        constexpr float TIME_TO_PROGRESS = 14;         // the time row's bottom -> the bar
        constexpr float DIVIDER_Y = 664;               // the hairline between the hero and the rails

        // rails of wide media items (two on screen, 2 x 846 + 36 = 1728): the poster as a small thumbnail (134 x 198,
        // the Poster texture drawn smaller, never enlarged), the title, one line of what to watch, the progress. No
        // box at rest; the focused one gets the tinted surface and the accent ring. Channels: the logo contained.
        constexpr float RAILS_Y = 688;                 // first rail heading
        constexpr float RAIL_HEADING_H = 54;           // heading line + gap to the cards
        constexpr float CARD_W = 846;
        constexpr float CARD_H = 198;                  // NG16-FIX1: the art 12.5 % larger (was 176)
        constexpr float CARD_ART_W = 134;              // the thumbnail (was 120)
        constexpr float CARD_GAP = 36;
        constexpr float CARD_PAD = 24;                 // the focused surface around the thumbnail and text
        constexpr float CARD_TEXT_X = CARD_ART_W + 34;                     // 168
        constexpr float CARD_TEXT_W = CARD_W - CARD_TEXT_X - CARD_PAD;     // 654
        constexpr float CARD_BAR_W = 232;
        constexpr float CARD_LOGO_PAD = 14;            // a channel logo's inset in its area
        constexpr float CARD_RING_GAP = 8;             // the focused surface reaches this far around the card
        constexpr float RAIL_GAP = 52;
        constexpr float RAIL_PITCH = RAIL_HEADING_H + CARD_H + RAIL_GAP;   // 304
        constexpr int CARDS_VISIBLE = 2;
        // the "more" chevron (Continue Watching / Recently Watched): on the rail's heading line, right-aligned to the
        // rail's right edge = the TV-safe edge
        constexpr float RAIL_MORE_RIGHT = SAFE_RIGHT;  // 1824
        constexpr float RAIL_MORE_CENTER_Y = 22;       // below the rail's top: the middle of its heading line
        constexpr float VIEW_BOTTOM = 950;             // a focused card and its surface end above the hints' hairline
    }

    // ---------------------------------------------------------------- Movies / Series
    namespace catalog {
        constexpr float GRID_X = MAIN_X;               // 462
        constexpr float GRID_Y = CONTENT_TOP;          // 150
        constexpr float GRID_W = SAFE_RIGHT - GRID_X;  // 1362 (incl. the 22 px scrollbar gutter)
        constexpr float SCROLL_GUTTER = 22;
        constexpr int COLUMNS = 7;
        constexpr int ROWS = 2;                        // whole rows; a third row peeks under the bottom fade
        constexpr int PEEK_ROWS = 1;
        constexpr float POSTER_W = 166;
        constexpr float POSTER_H = 249;                // 2:3
        constexpr float TITLE_GAP = 16;                // poster -> title (room for the focus scale)
        constexpr float CELL_H = POSTER_H + TITLE_GAP + 30 + 2 + 28;   // poster, title, meta = 325
        constexpr float ROW_GAP = 30;
        constexpr float GRID_H = ROWS * CELL_H + (ROWS - 1) * ROW_GAP;   // 680
        // 166 x 249 x 1.04 = 173 x 259: the 170 x 255 Poster texture is drawn at ~1:1 even when focused (1.06 made it
        // a visible 1.26x upscale with the v2 140 x 210 texture)
        constexpr float POSTER_FOCUS_SCALE = 1.04f;
        constexpr float RAIL_H = CONTENT_BOTTOM - CONTENT_TOP - 10;     // 800
    }

    // ---------------------------------------------------------------- details
    namespace detail {
        // the detail pages draw no backdrop: the navigation, the plain page, the sharp framed poster on the left and
        // the text column beside it (design-references/movie-details.webp, series-details.webp)
        constexpr float CRUMB_MARK_H = 26;

        constexpr float BUTTON_H = 64;
        constexpr float BUTTON_GAP = 18;
        constexpr float BUTTON_MIN_W = 150;
        constexpr float BUTTON_MAX_W = 460;
        constexpr float PROGRESS_H = 4;

        // movie: poster 96..436, text from 494; the technical columns under a hairline at 762
        constexpr float M_POSTER_W = 340;
        constexpr float M_POSTER_H = 510;
        constexpr float M_POSTER_X = SAFE_X;                       // 96..436
        constexpr float M_POSTER_Y = 196;                          // 196..706
        constexpr float M_TEXT_X = M_POSTER_X + M_POSTER_W + 58;   // 494
        constexpr float M_TEXT_W = SAFE_RIGHT - M_TEXT_X;          // 1330
        constexpr float M_PLOT_W = 940;
        constexpr float M_PROGRESS_W = 630;
        constexpr float M_BUTTONS_MIN_Y = 560;
        constexpr float M_INFO_Y = 762;                            // the hairline; columns 800..870

        // series: a smaller cover, the text and actions beside it, the seasons as tabs, four episode rows
        constexpr float S_COVER_W = 188;
        constexpr float S_COVER_H = 282;
        constexpr float S_COVER_X = SAFE_X;                        // 96..284
        constexpr float S_COVER_Y = 170;                           // 170..452
        constexpr float S_TEXT_X = S_COVER_X + S_COVER_W + 46;     // 330
        constexpr float S_TITLE_Y = 166;
        constexpr float S_TEXT_W = SAFE_RIGHT - S_TEXT_X;          // 1494
        constexpr float S_PLOT_W = 1000;
        constexpr float S_BUTTONS_Y = 392;
        constexpr float S_BUTTON_H = 58;                           // 392..450
        constexpr float S_TABS_RULE_Y = 480;                       // hairline above the season tabs
        constexpr float S_SEASONS_Y = 494;
        constexpr float S_SEASONS_W = CONTENT_W;
        constexpr float S_CHIP_H = 50;
        constexpr float S_CHIP_MIN_W = 100;
        constexpr float S_EPISODES_Y = 566;                        // under the tabs' hairline (548)
        constexpr float S_ROW_H = 90;
        constexpr float S_ROW_GAP = 6;
        constexpr float S_EPISODES_H = 4 * S_ROW_H + 3 * S_ROW_GAP;   // 378: four rows, 566..944
        constexpr float S_THUMB_W = 128;               // 16:9: a real landscape still, else the episode number tile
        constexpr float S_THUMB_H = 72;
    }

    // ---------------------------------------------------------------- Live TV
    namespace live {
        constexpr float LIST_Y = CONTENT_TOP;
        constexpr float LIST_H = 9 * 80 - 2;           // nine rows: 220..938
        constexpr float CH_X = MAIN_X;                 // 462
        constexpr float CH_W = 880;                    // 462..1342
        constexpr float CH_ROW_H = 78;
        constexpr float CH_ROW_GAP = 2;                // nine rows
        constexpr float NUM_W = 56;
        constexpr float LOGO_X = 72;
        constexpr float LOGO_W = 96;
        constexpr float LOGO_H = 56;
        constexpr float NAME_X = LOGO_X + LOGO_W + 24; // 192
        constexpr float PANEL_X = CH_X + CH_W + 40;    // 1382
        constexpr float PANEL_W = SAFE_RIGHT - PANEL_X; // 442
        constexpr float PANEL_H = 600;                 // 150..750: compact, no empty tail
        constexpr float PANEL_PAD = 32;
        constexpr float PANEL_LOGO_H = 212;            // 378 x 212 tile
        constexpr float WATCH_H = 64;
    }

    // ---------------------------------------------------------------- Search
    namespace search {
        constexpr float FIELD_Y = 164;
        constexpr float FIELD_H = 76;                  // full content width: 96..1824, under the navigation
        constexpr float KEYS_X = SAFE_X;
        constexpr float KEYS_Y = 268;
        constexpr float KEY_UNIT = 44;
        constexpr float KEY_GAP = 8;
        constexpr float KEY_H = 60;
        constexpr int KEY_COLUMNS = 12;                // units per keyboard row
        constexpr float KEYS_W = KEY_COLUMNS * KEY_UNIT + (KEY_COLUMNS - 1) * KEY_GAP;   // 616
        constexpr float RESULTS_X = 760;
        constexpr float RESULTS_W = SAFE_RIGHT - RESULTS_X;   // 1064
        constexpr float CHIPS_Y = KEYS_Y;
        constexpr float CHIP_H = 48;
        constexpr float SUMMARY_Y = 332;
        constexpr float LIST_Y = 374;
        constexpr float ROW_H = 92;
        constexpr float ROW_GAP = 4;
        constexpr float LIST_H = 6 * ROW_H + 5 * ROW_GAP;   // 572: six rows, 374..946
    }

    // ---------------------------------------------------------------- Settings
    namespace settings {
        constexpr float CAT_ROW_H = 60;
        constexpr float SECTION_Y = CONTENT_TOP;       // category name above the settings
        constexpr float LIST_X = MAIN_X;               // 462
        constexpr float LIST_Y = 272;                  // under the category's name (220)
        constexpr float LIST_W = 840;                  // 462..1302
        constexpr float LIST_H = CONTENT_BOTTOM - LIST_Y - 2;   // 744
        constexpr float ROW_H = 72;
        constexpr float DIVIDER_X = 1334;              // light vertical rule before the description
        constexpr float PANEL_X = 1366;
        constexpr float PANEL_W = SAFE_RIGHT - PANEL_X;   // 458
        constexpr int PALETTE_COLUMNS = 2;             // accent presets as a 2 x 5 grid (whole names)
    }

    // ---------------------------------------------------------------- Downloads
    namespace downloads {
        constexpr float TABS_Y = 212;                  // under the page line
        constexpr float TAB_H = 48;
        constexpr float LIST_Y = 280;
        constexpr float LIST_H = CONTENT_BOTTOM - LIST_Y - 2;   // 744
    }

    // ---------------------------------------------------------------- playback
    namespace player {
        constexpr float TOP_FADE_H = 300;              // eased: no band edge over bright video
        constexpr float TITLE_Y = 60;
        constexpr float CLOCK_FADE_H = 220;            // NG26: the clock's top fade (VOD player)
        constexpr float SUBTITLE_Y = 120;
        constexpr float BOTTOM_Y = 700;                // eased fade 700..1080
        constexpr float BAR_Y = 894;
        constexpr float BAR_H = 6;
        constexpr float TIME_Y = 918;
        // the V7 HUD (design-references/playback.webp): everything at the bottom over one shade - the times over a
        // thin bar, then the title (left), the transport (centre) and the track buttons (right), then the hints
        constexpr float H_SHADE_Y = 620;               // eased fade 620..1080
        constexpr float H_TIME_Y = 794;
        constexpr float H_BAR_Y = 842;
        constexpr float H_BAR_H = 4;
        constexpr float H_KNOB_R = 8;
        constexpr float H_TITLE_Y = 872;
        constexpr float H_META_Y = 934;
        constexpr float H_CONTROLS_CY = 916;           // the transport's centre line
        constexpr float H_PLAY_D = 76;
        constexpr float H_SKIP_D = 64;
        constexpr float H_SKIP_OFFSET = 106;           // centre of the play button to the centre of a skip button
        constexpr float H_TRACK_W = 96;
        constexpr float H_TRACK_H = 62;
        constexpr float H_TRACK_Y = 878;
        constexpr float H_TRACK_PITCH = 138;
        constexpr float H_TRACK_LABEL_Y = 946;
        // the track menus: a glass popover over the right end of the HUD, its bottom above the times
        constexpr float POP_W = 620;                   // NG16-FIX1: wide enough for every label (EN / TR) in full
        constexpr float POP_X = SAFE_RIGHT - POP_W;    // 1204 .. 1824
        constexpr float POP_BOTTOM = 786;
        constexpr float POP_TITLE_H = 76;
        constexpr float POP_ROW_H = 48;
        constexpr float POP_PAD = 14;
        constexpr int POP_ROWS = 9;
        constexpr float OPTIONS_W = 680;               // Playback Options panel (right edge of the screen)
        constexpr float OPTIONS_X = SCREEN_W - OPTIONS_W;      // 1240
        constexpr float OPTIONS_PAD = 48;
        constexpr float OPTIONS_LIST_W = OPTIONS_W - OPTIONS_PAD - SAFE_X;   // 536: ends at the safe edge
        constexpr float OPTIONS_ROW_H = 80;
        constexpr float OPTIONS_EDGE_W = 80;           // soft fade on the panel's left edge
        // the Next Episode card (the last ~7 s of an episode, independent of the HUD): a compact card in the lower
        // right that leaves the video dominant. It ends 100 px above the progress bar, so the bar, time, chips and
        // hints stay readable when the HUD is shown, and clear of subtitles: bottom position (mpv sub-pos 100) puts two
        // lines at ~ y 925 .. 1045, raised (88) at ~ y 815 .. 950 - the card ends at y 790, right of the centre.
        constexpr float NEXT_W = 500;
        constexpr float NEXT_H = 156;
        constexpr float NEXT_X = SAFE_RIGHT - NEXT_W;          // 1324 .. 1824
        constexpr float NEXT_Y = 790 - NEXT_H;                 // 634 .. 790
        constexpr float NEXT_PAD = 24;
        constexpr float NEXT_BAR_H = 3;                        // the countdown: a thin bar along the card's bottom
        constexpr float NEXT_BUTTON_H = 44;
        constexpr float NEXT_SLIDE = 24;                       // px the card slides in from the right
        constexpr double NEXT_SLIDE_SECONDS = 0.22;
    }

    // ---------------------------------------------------------------- Live player: channel list, groups, guide
    // Panels over the playing video (the picture goes on behind them): the channel list on the left edge (the group
    // list opens to its left, the channels move right), the guide on the right edge like the movie player's Playback
    // Options. Ten rows of 76 px, the hints at the panel's bottom; a soft fade where a panel meets the picture.
    namespace liveov {
        constexpr float PAD = 48;                              // after a panel's last column
        constexpr float EDGE_W = 80;
        constexpr float TITLE_Y = 70;
        constexpr float CONTEXT_Y = 126;                       // the count under a column title
        constexpr float LIST_Y = 180;
        constexpr float LIST_H = 780;                          // 180..960
        constexpr float ROW_H = 76;
        constexpr float ROW_GAP = 2;
        constexpr float GROUPS_X = SAFE_X;                     // 96..516
        constexpr float GROUPS_W = 420;
        constexpr float COL_GAP = 28;
        constexpr float CH_W = 700;
        constexpr float CH_X = SAFE_X;                         // alone: 96..796
        constexpr float CH_X_WITH_GROUPS = GROUPS_X + GROUPS_W + COL_GAP;      // 544..1244
        constexpr float DRAWER_W = CH_X + CH_W + PAD;                           // 844
        constexpr float DRAWER_W_WITH_GROUPS = CH_X_WITH_GROUPS + CH_W + PAD;   // 1292: 628 px of picture stay
        constexpr float NUM_W = 60;                            // channel number, right-aligned
        constexpr float LOGO_X = 76;
        constexpr float LOGO_W = 84;
        constexpr float LOGO_H = 50;
        constexpr float NAME_X = LOGO_X + LOGO_W + 20;         // 180
        constexpr float MARK_W = 64;                           // the playing mark and the favorite star
        constexpr float GUIDE_W = 680;
        constexpr float GUIDE_X = SCREEN_W - GUIDE_W;          // 1240
        constexpr float GUIDE_PAD = 48;
        constexpr float GUIDE_TEXT_W = GUIDE_W - GUIDE_PAD - SAFE_X;   // 536: ends at the safe edge
        constexpr float GUIDE_BAR_H = 6;
    }
}

#endif // PS4IPTV_UI_LAYOUT_H
