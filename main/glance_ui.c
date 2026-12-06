#include "glance_ui.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(glance_font);
LV_FONT_DECLARE(glance_display_24);
LV_FONT_DECLARE(glance_display_36);
LV_FONT_DECLARE(glance_hint_14);
extern const lv_image_dsc_t glance_broken_link;
extern const lv_image_dsc_t glance_quick_bell, glance_quick_silent, glance_quick_lock, glance_quick_sun,
                            glance_quick_speaker, glance_quick_wake, glance_quick_gear;
#define BG 0x09171F
#define PANEL 0x142932
#define EDGE 0x354B54
#define WHITE 0xFFF8EB
#define MUTED 0xD4DFDF
#define MINT 0xA4EECF
#define GOLD 0xFFC480
#define CORAL 0xFF716A
#define MUTE_RED 0xFF797D
#define MUTE_TINT 0x3F2D34 // MUTE_RED at 22% over BG, as in the approved SVG.
#define MUTE_EDGE 0x70434B
#define DISABLED 0x829398
#define CHARSET_HINT "当前通知字符集\n无法显示，请到手机查看"

static lv_obj_t *screen, *scroller;
static enum glance_page shown;
static uint32_t shown_uid;
static const char *const settings[SETTING_COUNT] = {
    [SOUND] = "静音模式", [RINGTONE] = "铃声", [VOLUME] = "提示音量",
    [DISCONNECT_ALERT] = "断连提醒", [DISCONNECT_SOUND] = "断连提示音",
    [BRIGHTNESS] = "屏幕亮度", [TIMEOUT] = "自动熄屏", [LIMIT] = "保留上限", [WAKE] = "通知亮屏",
    [HIDE_WAKE_BODY] = "亮屏隐藏正文", [PREVIEW] = "首页预览", [OPEN_RULES] = "通知规则",
    [OPEN_SECURITY] = "安全", [PAIR] = "iPhone 配对", [OPEN_ABOUT] = "关于",
};

static lv_obj_t *block(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    return o;
}

static lv_obj_t *label(lv_obj_t *p, int x, int y, int w, const lv_font_t *font,
                       uint32_t color, const char *text)
{
    lv_obj_t *o = lv_label_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_width(o, w);
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_line_space(o, 3, 0);
    lv_label_set_text(o, text);
    return o;
}

static lv_obj_t *text(int x, int y, int w, uint32_t color, const char *s)
{
    return label(screen, x, y, w, &glance_font, color, s);
}

static lv_obj_t *fit(int x, int y, int w, uint32_t color, const char *s)
{
    lv_obj_t *o = text(x, y, w, color, s);
    lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(o, 25);
    return o;
}

static void right(int x, int y, int w, uint32_t color, const char *s)
{
    lv_obj_set_style_text_align(text(x, y, w, color, s), LV_TEXT_ALIGN_RIGHT, 0);
}

static void rule(int y) { block(screen, 16, y, 208, 1, EDGE, 0); }

static void footer(const char *left, const char *end)
{
    rule(278);
    if (left) text(16, 287, 104, MUTED, left);
    if (end) right(120, 287, 104, MINT, end);
}

static void centered(int x, int y, int w, uint32_t color, const char *value);

static void home_footer(const glance_view_t *v, bool hidden)
{
    rule(255);
    const bool checking = v->guard == GLANCE_GUARD_CHECKING;
    const uint32_t ink = checking ? DISABLED : MUTED;
    if (!checking && v->resume_on_key) {
        right(125, 261, 99, MINT, "按键 返回");
        return;
    }
    text(16, 261, 111, ink, "上下 浏览");
    if (checking || v->count) right(125, 261, 99, checking ? DISABLED : MINT, hidden ? "OK 显示" : "OK 详情");
    text(16, 285, 38, ink, "长按");
    label(screen, 57, 290, 13, &lv_font_montserrat_14, ink, LV_SYMBOL_UP);
    text(70, 285, 37, ink, "清除");
    block(screen, 108, 286, 1, 18, EDGE, 0);
    label(screen, 112, 289, 24, &lv_font_montserrat_14, ink, "OK");
    text(137, 285, 36, ink, "设置");
    block(screen, 173, 286, 1, 18, EDGE, 0);
    label(screen, 178, 289, 13, &lv_font_montserrat_14, ink, LV_SYMBOL_DOWN);
    text(187, 285, 40, ink, "工具");
}

#define HEADER_RULE_Y 45

static void heading(const char *title, bool can_go_back)
{
    text(16, 16, can_go_back ? 158 : 208, WHITE, title);
    if (can_go_back) {
        label(screen, 180, 19, 12, &lv_font_montserrat_14, MINT, LV_SYMBOL_LEFT);
        lv_obj_t *key = block(screen, 196, 17, 28, 19, BG, 4);
        lv_obj_set_style_border_width(key, 1, 0);
        lv_obj_set_style_border_color(key, lv_color_hex(MINT), 0);
        lv_obj_set_style_border_opa(key, LV_OPA_70, 0);
        lv_obj_t *caption = label(screen, 196, 19, 28, &lv_font_montserrat_14, MINT, "OK");
        lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    }
    rule(HEADER_RULE_Y);
}

static void battery_icon(int soc, bool muted)
{
    const int x = 192, y = 19;
    const glance_battery_icon_t icon = glance_battery_icon(soc);
    const uint32_t ink = icon.low ? CORAL : MUTED;
    block(screen, x, y, 27, 15, ink, 4);
    block(screen, x + 2, y + 2, 23, 11, BG, 2);
    block(screen, x + 27, y + 4, 3, 7, ink, 1);
    if (icon.critical) {
        // Break both edges so the mark can use the full height of the shell.
        block(screen, x + 10, y, 7, 15, BG, 0);
        block(screen, x + 12, y, 3, 9, WHITE, 1);
        block(screen, x + 12, y + 12, 3, 3, WHITE, LV_RADIUS_CIRCLE);
    } else {
        for (unsigned i = 0; i < icon.segments; ++i) block(screen, x + 4 + 5*i, y + 4, 4, 7, ink, 1);
    }
    if (muted) {
        label(screen, 166, 19, 18, &lv_font_montserrat_14, MUTED, LV_SYMBOL_BELL);
        for (int i = 0; i < 13; ++i) block(screen, 166 + i, 19 + i, 3, 2, BG, 0);
        for (int i = 0; i < 13; ++i) block(screen, 167 + i, 19 + i, 1, 2, MUTED, 0);
    }
}

static void status_strip(const glance_view_t *v)
{
    const uint32_t connection = v->link == GLANCE_READY ? MINT : v->link == GLANCE_AUTHORIZE ? GOLD : MUTED;
    block(screen, 17, 19, 11, 15, connection, 3);
    block(screen, 19, 21, 7, 11, BG, 2);
    block(screen, 21, 29, 3, 1, connection, 0);
    block(screen, 34, 24, 5, 5, connection, 2);
    label(screen, 53, 19, 17, &lv_font_montserrat_14, v->bars ? MINT : MUTED, LV_SYMBOL_BLUETOOTH);
    for (unsigned i = 0; i < 4; ++i) {
        int h = 4 + 3 * i;
        block(screen, 72 + 8*i, 33 - h, 5, h, v->bars > i ? MINT : EDGE, 1);
    }
    battery_icon(v->battery, !v->settings.sound);
    rule(HEADER_RULE_Y);
}

static const char *status(glance_link_t link)
{
    switch (link) {
    case GLANCE_READY: return "iPhone 在线";
    case GLANCE_AUTHORIZE: return "等待通知授权";
    case GLANCE_CONNECT: return "等待重新连接";
    case GLANCE_BT_ERROR: return "蓝牙不可用";
    default: return "等待配对";
    }
}

static const char *category(uint8_t type)
{
    static const char *const names[GLANCE_CATEGORY_COUNT] = {
        "其他", "来电", "未接来电", "语音留言", "社交", "日程", "邮件", "新闻", "健康与健身", "商业与财务",
        "位置", "娱乐",
    };
    return names[glance_category(type)];
}

static const char *category_symbol(uint8_t type)
{
    switch (type) {
    case 1: case 2: case 3: return LV_SYMBOL_CALL;
    case 5: return LV_SYMBOL_LIST;
    case 6: return LV_SYMBOL_ENVELOPE;
    case 8: return LV_SYMBOL_PLUS;
    default: return LV_SYMBOL_BELL;
    }
}

enum { NOTICE_ICON_SIZE = 32, SILENT_BADGE_SIZE = 16, SILENT_BADGE_OFFSET = 22 };

// Native-size binary A8 pixels: no resampling or fractional-coverage strokes.
// The diagonal advances one pixel per row and is up to three pixels wide.
#define BADGE_PIXEL(row, bit) ((row) & (1u << (bit)) ? 255 : 0)
#define BADGE_ROW(row) \
    BADGE_PIXEL(row, 15), BADGE_PIXEL(row, 14), BADGE_PIXEL(row, 13), BADGE_PIXEL(row, 12), \
    BADGE_PIXEL(row, 11), BADGE_PIXEL(row, 10), BADGE_PIXEL(row, 9), BADGE_PIXEL(row, 8), \
    BADGE_PIXEL(row, 7), BADGE_PIXEL(row, 6), BADGE_PIXEL(row, 5), BADGE_PIXEL(row, 4), \
    BADGE_PIXEL(row, 3), BADGE_PIXEL(row, 2), BADGE_PIXEL(row, 1), BADGE_PIXEL(row, 0)
static const LV_ATTRIBUTE_MEM_ALIGN uint8_t silent_badge_pixels[] = {
    BADGE_ROW(0x0000), // ................
    BADGE_ROW(0x0000), // ................
    BADGE_ROW(0x31C0), // ..##...###......
    BADGE_ROW(0x3BE0), // ..###.#####.....
    BADGE_ROW(0x1C70), // ...###...###....
    BADGE_ROW(0x0E38), // ....###...###...
    BADGE_ROW(0x1718), // ...#.###...##...
    BADGE_ROW(0x1B98), // ...##.###..##...
    BADGE_ROW(0x19DC), // ...##..###.###..
    BADGE_ROW(0x30EC), // ..##....###.##..
    BADGE_ROW(0x3070), // ..##.....###....
    BADGE_ROW(0x3FF8), // ..###########...
    BADGE_ROW(0x3FDC), // ..########.###..
    BADGE_ROW(0x030E), // ......##....###.
    BADGE_ROW(0x0186), // .......##....##.
    BADGE_ROW(0x0000), // ................
};
#undef BADGE_ROW
#undef BADGE_PIXEL
_Static_assert(sizeof(silent_badge_pixels) == SILENT_BADGE_SIZE * SILENT_BADGE_SIZE, "Invalid badge dimensions");
static const lv_image_dsc_t silent_badge_image = {
    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
               .w = SILENT_BADGE_SIZE, .h = SILENT_BADGE_SIZE, .stride = SILENT_BADGE_SIZE},
    .data_size = sizeof(silent_badge_pixels), .data = silent_badge_pixels,
};

static void draw_mask_icon(lv_event_t *e);

static void icon(int x, int y, const glance_notice_t *notice, uint32_t backdrop)
{
    const uint8_t type = notice->category;
    const uint32_t bg = notice->unread ? 0x474031 : 0x243D46;
    const uint32_t ink = notice->unread ? GOLD : MINT;
    block(screen, x, y, NOTICE_ICON_SIZE, NOTICE_ICON_SIZE, bg, 8);
    if (type == 4 || !strcmp(notice->app, "com.tencent.xin") || !strcmp(notice->app, "com.apple.MobileSMS")) {
        block(screen, x+7, y+8, 18, 13, ink, 4);
        block(screen, x+9, y+19, 4, 5, ink, 1);
        for (int i = 0; i < 3; ++i) block(screen, x+10+5*i, y+13, 2, 2, bg, 1);
    } else {
        lv_obj_t *o = label(screen, x, y+7, NOTICE_ICON_SIZE, &lv_font_montserrat_14, ink, category_symbol(type));
        lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    }
    if (notice->rule_silent) {
        // A matching knockout clears only the lower-right corner of the category tile.
        const int left = x + SILENT_BADGE_OFFSET, top = y + SILENT_BADGE_OFFSET;
        block(screen, left, top, 18, 18, backdrop, LV_RADIUS_CIRCLE);
        lv_obj_t *glyph = block(screen, left+1, top+1, SILENT_BADGE_SIZE, SILENT_BADGE_SIZE, backdrop, 0);
        lv_obj_set_style_bg_opa(glyph, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(glyph, lv_color_hex(0xC1CED0), 0);
        lv_obj_add_event_cb(glyph, draw_mask_icon, LV_EVENT_DRAW_MAIN, (void *)&silent_badge_image);
    }
}

// Incoming UTF-8 has been validated in the protocol layer. Make the fallback
// explicit so unsupported CJK/emoji never appears as an empty notification.
static void display_string(char *dst, size_t cap, const char *src, bool single_line)
{
    size_t w = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && w + 1 < cap) {
        size_t n = *s < 0x80 ? 1 : *s < 0xE0 ? 2 : *s < 0xF0 ? 3 : 4;
        uint32_t cp = n == 1 ? *s : *s & (0x7f >> n);
        for (size_t i = 1; i < n; ++i) cp = (cp << 6) | (s[i] & 0x3f);
        lv_font_glyph_dsc_t d;
        if (cp == 0xfe0e || cp == 0xfe0f || cp == 0x200d) { s += n; continue; }
        if (cp == '\n') dst[w++] = single_line ? ' ' : '\n';
        else if (lv_font_get_glyph_dsc(&glance_font, &d, cp, 0) && !d.is_placeholder) {
            if (w + n >= cap) break;
            memcpy(dst + w, s, n);
            w += n;
        } else {
            static const char box[] = "□";
            if (w + sizeof(box) > cap) break;
            memcpy(dst + w, box, sizeof(box)-1);
            w += sizeof(box)-1;
        }
        s += n;
    }
    dst[w] = '\0';
}

static void source(const glance_notice_t *n, char out[GLANCE_NAME * 2])
{
    const char *name = n->name;
    if (!*name && n->app[0]) {
        // When the display name isn't shared, prefer the short bundle suffix.
        name = strrchr(n->app, '.');
        name = name && name[1] ? name + 1 : n->app;
    }
    if (!*name) name = category(n->category);
    display_string(out, GLANCE_NAME * 2, name, true);
}

static void notice_metadata(const glance_view_t *v, int x, int y, int width)
{
    char app[GLANCE_NAME * 2], when[32];
    source(&v->detail, app);
    const uint32_t seconds = v->now_s - v->detail.received_s;
    if (!v->detail.received_s) snprintf(when, sizeof(when), "·已同步");
    else if (seconds < 60) snprintf(when, sizeof(when), "·刚刚");
    else if (seconds < 3600) snprintf(when, sizeof(when), "·%u 分钟前", (unsigned)(seconds / 60));
    else if (seconds < 86400) snprintf(when, sizeof(when), "·%u 小时前", (unsigned)(seconds / 3600));
    else snprintf(when, sizeof(when), "·%u 天前", (unsigned)(seconds / 86400 > 99 ? 99 : seconds / 86400));

    lv_point_t name_size, time_size;
    lv_text_get_size(&name_size, app, &glance_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&time_size, when, &glance_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int gap = 2;
    const int max_name = width - time_size.x - gap;
    const int name_width = name_size.x < max_name ? name_size.x : max_name;
    lv_obj_t *name = text(x, y, name_width, MINT, app);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_height(name, 24);
    text(x + name_width + gap, y, time_size.x + 1, MUTED, when);
}

static void lock_symbol(int x, int y, uint32_t ink)
{
    block(screen, x+3, y, 10, 12, ink, 5);
    block(screen, x+5, y+2, 6, 8, PANEL, 3);
    block(screen, x, y+7, 16, 11, ink, 3);
    block(screen, x+2, y+9, 12, 7, PANEL, 2);
}

static void pin_dots(int y, unsigned count)
{
    for (unsigned i = 0; i < GLANCE_PIN_LENGTH; ++i) {
        const int x = 69 + 30*i;
        block(screen, x, y, 12, 12, i < count ? MINT : DISABLED, 6);
        if (i >= count) block(screen, x+1, y+1, 10, 10, PANEL, 5);
    }
}

static void retry_text(const glance_view_t *v, int y)
{
    char value[12];
    snprintf(value, sizeof(value), "%u", v->retry_seconds);
    lv_obj_set_style_text_align(label(screen, 16, y, 208, &glance_display_36, GOLD, value), LV_TEXT_ALIGN_CENTER, 0);
}

static void checking_card(const glance_view_t *v)
{
    right(177, 64, 39, DISABLED, "...");
    block(screen, 25, 112, 32, 32, EDGE, 8);
    block(screen, 66, 114, 76, 7, EDGE, 3);
    block(screen, 66, 132, 103, 7, EDGE, 3);
    block(screen, 25, 160, 164, 7, EDGE, 3);
    block(screen, 25, 181, 116, 7, EDGE, 3);
    home_footer(v, false);
}

static void locked_notice(const glance_view_t *v)
{
    status_strip(v);
    block(screen, 12, 56, 216, 192, PANEL, 10);
    block(screen, 12, 68, 3, 21, GOLD, 1);
    text(24, 65, 98, WHITE, "通知");
    lock_symbol(200, 67, MINT);
    block(screen, 24, 94, 192, 1, EDGE, 0);
    icon(104, 121, &v->detail, PANEL);
    char app[GLANCE_NAME * 2];
    source(&v->detail, app);
    lv_obj_t *name = fit(24, 170, 192, MINT, app);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    centered(16, 205, 208, MUTED, "解锁后查看内容");
    rule(255);
    right(125, 270, 99, MINT, "OK 查看");
}

static void unlock_page(const glance_view_t *v)
{
    status_strip(v);
    block(screen, 95, 59, 50, 50, PANEL, 25);
    lock_symbol(112, 75, MINT);
    const bool unavailable = v->security_message == GLANCE_SECURITY_UNAVAILABLE;
    const bool waiting = v->retry_seconds != 0;
    if (unavailable) {
        centered(16, 126, 208, GOLD, "无法读取密码设置");
        centered(16, 164, 208, MUTED, "请重启设备后重试");
    } else if (waiting) {
        centered(16, 122, 208, WHITE, "输错次数过多");
        retry_text(v, 152);
        centered(16, 201, 208, MUTED, "秒后可继续输入");
    } else {
        if (v->security_message == GLANCE_SECURITY_WRONG) centered(16, 127, 208, GOLD, "密码错误，请重试");
        else centered(16, 127, 208, WHITE, "输入密码");
        pin_dots(173, v->pin_count);
        static const char *const keys[] = {LV_SYMBOL_UP, LV_SYMBOL_DOWN, "OK"};
        for (unsigned i = 0; i < 3; ++i) {
            const int x = 55 + 48*i;
            block(screen, x, 217, 34, 24, PANEL, 5);
            lv_obj_set_style_text_align(label(screen, x, 220, 34, &lv_font_montserrat_14, MUTED, keys[i]),
                                        LV_TEXT_ALIGN_CENTER, 0);
        }
    }
    rule(271);
    text(16, 280, 100, waiting || unavailable ? DISABLED : MUTED, "短按 输入");
    right(104, 280, 120, waiting || unavailable ? DISABLED : MINT, "长按 OK 清空");
}

static void home(const glance_view_t *v)
{
    char tmp[32];
    status_strip(v);
    block(screen, 12, 56, 216, 192, PANEL, 10);
    block(screen, 12, 68, 3, 21, v->guard == GLANCE_GUARD_OPEN && v->detail.unread ? GOLD : MINT, 1);
    text(24, 65, 98, WHITE, "通知");
    block(screen, 24, 94, 192, 1, EDGE, 0);
    if (v->guard == GLANCE_GUARD_CHECKING) { checking_card(v); return; }
    if (v->count) snprintf(tmp, sizeof(tmp), "%u / %u", v->selected + 1, v->count);
    else snprintf(tmp, sizeof(tmp), "—");
    right(151, 65, 65, MUTED, tmp);
    const bool hidden = v->home_preview == GLANCE_PREVIEW_PRIVATE;
    if (v->count) {
        const bool preview = v->home_preview == GLANCE_PREVIEW_CONTENT;
        char clean[GLANCE_BODY * 2];
        if (preview) display_string(clean, sizeof(clean), v->detail.title, true);
        const bool has_title = preview && *clean;
        const int line_height = lv_font_get_line_height(&glance_font);
        const int header_top = 100;
        const int title_y = header_top + line_height + 1;
        const int center_y = (header_top + title_y + line_height) / 2;
        // Anchor the icon once; center either one metadata line or the two-line group beside it.
        icon(25, center_y - NOTICE_ICON_SIZE / 2, &v->detail, PANEL);
        notice_metadata(v, 66, has_title ? header_top : center_y - line_height / 2, 149);
        if (preview) {
            if (has_title) fit(66, title_y, 149, WHITE, clean);
            display_string(clean, sizeof(clean), v->detail.body, false);
            const char *message = v->detail.show_charset_hint ? CHARSET_HINT : *clean ? clean :
                                  has_title ? "" : "按 OK 查看详情";
            if (*message) {
                lv_obj_t *body = text(25, 152, 192, MUTED, message);
                lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_DOTS);
                lv_obj_set_height(body, 91);
            }
        } else {
            text(25, 161, 192, WHITE, hidden ? "自动亮屏不显示正文" : "首页仅显示通知来源");
            if (!v->resume_on_key) text(25, 193, 192, MINT, hidden ? "按 OK 显示正文" : "按 OK 查看详情");
        }
    } else {
        text(25, 133, 192, WHITE, v->link == GLANCE_READY ? "没有新通知" : status(v->link));
        text(25, 188, 192, MUTED, v->link == GLANCE_READY ? "新通知会显示在这里。" : "在配对页查看连接指引。");
    }
    home_footer(v, hidden);
}

static void detail(const glance_view_t *v, int32_t scroll)
{
    heading("通知详情", true);
    char textbuf[GLANCE_BODY*2];
    icon(16, 66, &v->detail, BG);
    notice_metadata(v, 58, 71, 166);
    rule(108);
    scroller = block(screen, 16, 120, 208, 150, BG, 0);
    lv_obj_add_flag(scroller, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(scroller, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scroller, LV_SCROLLBAR_MODE_AUTO);
    int y = 0;
    display_string(textbuf, sizeof(textbuf), v->detail.title, false);
    if (*textbuf) {
        lv_obj_t *title = label(scroller, 0, 0, 198, &glance_font, WHITE, textbuf);
        lv_obj_update_layout(title);
        y = lv_obj_get_height(title) + 10;
    }
    display_string(textbuf, sizeof(textbuf), v->detail.body, false);
    const char *body = v->detail.show_charset_hint ? CHARSET_HINT : *textbuf ? textbuf : "iPhone 未提供正文";
    if (*body) label(scroller, 0, y, 198, &glance_font, y ? MUTED : WHITE, body);
    lv_obj_update_layout(scroller);
    lv_obj_scroll_to_y(scroller, scroll, LV_ANIM_OFF);
    footer("上下 滚动", NULL);
    right(98, 287, 126, MINT, "长按下 规则");
}

static const char *rule_value(uint8_t value, bool app)
{
    if (value == RULE_SILENT) return "静默通知";
    if (value == RULE_BLOCK) return "屏蔽";
    return app ? "跟随类别" : "提醒并收录";
}

static uint32_t rule_ink(uint8_t value) { return value == RULE_BLOCK ? GOLD : MINT; }

static void rule_highlight(int y, int height, uint32_t fill)
{
    block(screen, 12, y, 216, height, fill, 6);
    block(screen, 13, y+5, 4, height-10, MINT, 2);
}

static void rule_app_name(const glance_app_rule_t *app, char name[GLANCE_NAME * 2])
{
    const char *s = app->name;
    if (!*s) {
        const char *suffix = strrchr(app->app, '.');
        s = suffix && suffix[1] ? suffix + 1 : app->app;
    }
    display_string(name, GLANCE_NAME * 2, s, true);
    if (!*name) strcpy(name, "未知 App");
}

static void rule_list_row(int y, bool selected, const char *name, const char *value, uint32_t ink)
{
    if (selected) rule_highlight(y, 29, PANEL);
    fit(23, y+4, 105, WHITE, name);
    right(129, y+4, 88, ink, value);
}

static void rules_page(const glance_view_t *v)
{
    heading("通知规则", true);
    rule_list_row(60, v->rule_row == 0, "类别规则", ">", MINT);
    rule_list_row(91, v->rule_row == 1, "App 规则", ">", MINT);
    rule_list_row(122, v->rule_row == 2, "通知提醒", v->rules->important_only ? "仅重要" : "按规则", MINT);
    footer(v->rule_error ? "保存失败" : "上下 选择", v->rule_row < 2 ? "OK 打开" : "OK 切换");
}

static void rule_card(int y, const char *title, const char *target, const char *name,
                      const char *value, uint32_t ink, bool selected)
{
    block(screen, 12, y, 216, 78, PANEL, 8);
    text(24, y+7, 82, MUTED, title);
    lv_obj_t *label = fit(106, y+7, 110, WHITE, target);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    // Highlight the editable value row only, never the name/category above it.
    if (selected) rule_highlight(y+38, 36, 0x28505A);
    text(24, y+46, 100, selected ? MINT : WHITE, name);
    right(126, y+46, 90, ink, value);
}

static void rule_context(const glance_view_t *v)
{
    heading("通知规则", true);
    char name[GLANCE_NAME * 2];
    rule_app_name(v->rule_app, name);
    const bool known = v->rule_app->app[0] != 0;
    rule_card(60, "此 App", name, "App 规则", known ? rule_value(v->app_draft, true) : "不可设置",
              known ? rule_ink(v->app_draft) : MUTED, v->rule_row == 0);
    rule_card(148, "通知类别", category(v->rule_category), "类别规则", rule_value(v->category_draft, false),
              rule_ink(v->category_draft), v->rule_row == 1);
    text(16, 242, 208, DISABLED, "App 规则优先于类别规则");
    if (v->rule_error == 2) footer("名额已满", "先删旧规则");
    else if (v->rule_error) footer("保存失败", "长按OK重试");
    else footer("上下 选择", "OK 切换");
}

static void rule_categories(const glance_view_t *v)
{
    heading("类别规则", true);
    const unsigned first = v->rule_row < 7 ? 0 : v->rule_row - 6;
    for (unsigned row = first; row < first + 7 && row < GLANCE_CATEGORY_COUNT; ++row) {
        const uint8_t type = (row + 1) % GLANCE_CATEGORY_COUNT;
        const uint8_t value = v->rules->category[type];
        rule_list_row(60 + 31*(row-first), row == v->rule_row, category(type),
                      row ? rule_value(value, false) : "单独处理", row ? rule_ink(value) : MUTED);
    }
    footer(v->rule_error ? "保存失败" : "上下 选择", "OK 切换");
}

static void rule_apps(const glance_view_t *v)
{
    heading("App 规则", true);
    char capacity[16];
    snprintf(capacity, sizeof(capacity), "%u / %u", (unsigned)v->rules->count, (unsigned)GLANCE_APP_RULE_MAX);
    text(23, 56, 121, MUTED, "已设置的 App");
    right(145, 56, 72, MUTED, capacity);
    if (!v->rules->count) {
        text(23, 104, 194, WHITE, "没有已设置的 App 规则");
        text(23, 146, 194, MUTED, "在通知详情中长按下键添加。");
        return;
    }
    const unsigned first = v->rule_row < 6 ? 0 : v->rule_row - 5;
    for (unsigned row = first; row < first + 6 && row < v->rules->count; ++row) {
        const glance_app_rule_t *app = &v->rules->apps[row];
        char name[GLANCE_NAME * 2];
        rule_app_name(app, name);
        rule_list_row(91 + 31*(row-first), row == v->rule_row, name, rule_value(app->rule, true), rule_ink(app->rule));
    }
    footer("上下 选择", "OK 管理");
}

static void rule_app_edit(const glance_view_t *v)
{
    heading("管理 App 规则", true);
    char name[GLANCE_NAME * 2];
    rule_app_name(v->rule_app, name);
    fit(23, 60, 194, WHITE, name);
    for (unsigned i = 0; i < RULE_COUNT; ++i) {
        const uint8_t option = (i + 1) % RULE_COUNT;
        const int y = 97 + 34*i;
        if (v->app_draft == option) rule_highlight(y, 29, PANEL);
        text(23, y+4, 190, option == RULE_DEFAULT ? GOLD : WHITE,
             option == RULE_DEFAULT ? "删除规则" : rule_value(option, true));
    }
    if (v->app_draft == RULE_DEFAULT) text(23, 219, 194, MUTED, "删除后跟随类别规则");
    footer(v->rule_error ? "保存失败" : "上下 选择", v->app_draft == RULE_DEFAULT ? "OK 删除" : "OK 保存");
}

static void draw_mask_icon(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.src = lv_event_get_user_data(e);
    image.recolor = lv_obj_get_style_text_color(obj, 0); // Tint the A8 coverage mask.
    lv_draw_image(lv_event_get_layer(e), &image, &area);
}

static void quick_controls(const glance_view_t *v)
{
    static const lv_image_dsc_t *const icons[QUICK_COUNT] = {
        [QUICK_MUTE] = &glance_quick_bell, [QUICK_LOCK] = &glance_quick_lock, [QUICK_BRIGHTNESS] = &glance_quick_sun,
        [QUICK_VOLUME] = &glance_quick_speaker, [QUICK_WAKE] = &glance_quick_wake, [QUICK_SETTINGS] = &glance_quick_gear,
    };
    enum { TILE_W = 104, TILE_H = 80, COLUMN_GAP = 8, ROW_GAP = 6 };
    heading("快捷控制", true);
    if (v->save_failed) right(96, 16, 76, GOLD, "保存失败");
    for (enum glance_quick_item item = QUICK_MUTE; item < QUICK_COUNT; ++item) {
        const enum glance_setting setting = glance_quick_setting(item);
        const glance_level_meter_t meter = glance_setting_meter(&v->settings, setting);
        const bool enabled = glance_quick_enabled(&v->settings, v->password_enabled, item);
        const bool muted = item == QUICK_MUTE && !v->settings.sound;
        const bool wake_on = item == QUICK_WAKE && v->settings.wake;
        const bool selected = enabled && v->quick_item == item;
        const uint32_t ink = !enabled ? DISABLED : muted ? MUTE_RED : wake_on ? MINT : WHITE;
        const uint32_t bg = !enabled ? 0x1A2328 : muted ? MUTE_TINT : wake_on ? 0x254B3E : PANEL;
        const uint32_t border = selected ? (muted ? MUTE_RED : MINT) : !enabled ? 0x303B41 :
                                muted ? MUTE_EDGE : wake_on ? 0x446F5D : EDGE;
        const int x = 12 + (int)(item % 2) * (TILE_W + COLUMN_GAP);
        const int y = HEADER_RULE_Y + 9 + (int)(item / 2) * (TILE_H + ROW_GAP);
        lv_obj_t *tile = block(screen, x, y, TILE_W, TILE_H, bg, 11);
        lv_obj_set_style_border_width(tile, selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(tile, lv_color_hex(border), 0);

        const lv_image_dsc_t *icon = muted ? &glance_quick_silent : icons[item];
        lv_obj_t *slot = block(screen, x + (TILE_W - icon->header.w)/2, y + (meter.count ? 8 : 14),
                               icon->header.w, icon->header.h, bg, 0);
        lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(slot, lv_color_hex(ink), 0);
        lv_obj_add_event_cb(slot, draw_mask_icon, LV_EVENT_DRAW_MAIN, (void *)icon);
        const char *name = item == QUICK_LOCK ? "手动锁定" : item == QUICK_SETTINGS ? "系统设置" : settings[setting];
        centered(x, y + (meter.count ? 39 : 47), TILE_W, ink, name);
        const int start = x + (TILE_W - ((int)meter.count * 14 - 2))/2;
        for (int i = 0; i < meter.count; ++i)
            block(screen, start + 14*i, y + 66, 12, 4, i < meter.lit ? MINT : enabled ? 0x4D666D : 0x455458, 2);
    }
}

static void settings_page(const glance_view_t *v)
{
    heading("系统设置", true);
    char timeout[24], limit[24];
    if (v->settings.timeout) snprintf(timeout, sizeof(timeout), "%u 秒", v->settings.timeout);
    else snprintf(timeout, sizeof(timeout), "常亮");
    snprintf(limit, sizeof(limit), "%u 条", v->settings.limit);
    const char *const rings[GLANCE_TONE_COUNT] = {"松木", "木语", "微光"};
    const char *values[SETTING_COUNT] = {
        [SOUND] = v->settings.sound ? "关" : "开", [RINGTONE] = rings[v->settings.ringtone],
        [DISCONNECT_ALERT] = v->settings.disconnect_alert ? "开" : "关",
        [DISCONNECT_SOUND] = v->settings.disconnect_sound ? "开" : "关",
        [TIMEOUT] = timeout, [LIMIT] = limit, [WAKE] = v->settings.wake ? "开" : "关",
        [HIDE_WAKE_BODY] = v->settings.hide_wake_body ? "开" : "关",
        [PREVIEW] = v->settings.preview ? "完整" : "仅来源", [OPEN_RULES] = ">", [OPEN_SECURITY] = ">",
        [PAIR] = ">", [OPEN_ABOUT] = ">",
    };
    enum { VISIBLE_SETTINGS = 7 };
    const unsigned first = v->setting < VISIBLE_SETTINGS ? 0 : v->setting + 1 - VISIBLE_SETTINGS;
    for (unsigned i = first; i < first + VISIBLE_SETTINGS && i < SETTING_COUNT; ++i) {
        int y = 60 + 31*(i-first);
        const bool selected = v->setting == i;
        if (selected) {
            block(screen, 12, y, 216, 29, PANEL, 6);
            block(screen, 13, y+5, 3, 19, MINT, 1);
        }
        const bool enabled = glance_setting_enabled(&v->settings, i);
        text(23, y+4, 128, !enabled ? DISABLED : selected ? MINT : WHITE, settings[i]);
        const glance_level_meter_t meter = glance_setting_meter(&v->settings, i);
        if (meter.count) {
            for (int j = 0; j < meter.count; ++j) {
                const int h = 5 + 4*j;
                block(screen, 219 - 8*((int)meter.count - j), y + 20 - h, 6, h,
                      j < meter.lit ? MINT : enabled ? 0x4D666D : 0x455458, 1);
            }
        } else right(140, y+4, 77, enabled ? MINT : DISABLED, values[i]);
    }
    const bool opens_page = v->setting == OPEN_RULES || v->setting == OPEN_SECURITY ||
                            v->setting == PAIR || v->setting == OPEN_ABOUT;
    const bool adjusts_level = v->setting == BRIGHTNESS || v->setting == VOLUME;
    footer(v->save_failed ? "保存失败" : "上下 选择", opens_page ? "OK 打开" : adjusts_level ? "OK 调档" : "OK 切换");
}

static void security_page(const glance_view_t *v)
{
    heading("安全", true);
    const bool enabled = v->password_enabled;
    text(23, 53, 194, enabled ? MINT : MUTED, enabled ? "密码已启用" : "密码未启用");
    static const char *const actions[] = {
        [SECURITY_SET_OR_AUTO] = "离手机自动上锁", [SECURITY_RANGE] = "上锁距离",
        [SECURITY_LOCK_NOW] = "立即上锁", [SECURITY_CHANGE] = "更改密码", [SECURITY_OFF] = "关闭密码",
    };
    static const char *const ranges[] = {
        [GLANCE_RANGE_NEAR] = "近", [GLANCE_RANGE_MEDIUM] = "中", [GLANCE_RANGE_FAR] = "远",
    };
    unsigned visible = 0;
    for (unsigned i = 0, count = enabled ? SECURITY_ROW_COUNT : 1; i < count; ++i) {
        if (!v->automatic_lock && i == SECURITY_RANGE) continue;
        const int y = 78 + 29*visible++;
        const bool selected = i == v->security_row;
        if (selected) {
            block(screen, 12, y, 216, 27, PANEL, 6);
            block(screen, 13, y+4, 3, 19, MINT, 1);
        }
        text(23, y+3, 159, selected ? MINT : WHITE, enabled ? actions[i] : "设置密码");
        right(183, y+3, 34, MINT, !enabled ? ">" : i == SECURITY_SET_OR_AUTO ?
              (v->automatic_lock ? "开" : "关") : i == SECURITY_RANGE ? ranges[v->lock_range] : ">");
    }
    if (v->security_message == GLANCE_SECURITY_PAIR) text(23, 237, 194, GOLD, "请先配对 iPhone");
    else if (v->security_message == GLANCE_SECURITY_SAVE) text(23, 237, 194, GOLD, "保存失败，设置未更改");
    else if (enabled && v->security_row == SECURITY_SET_OR_AUTO) {
        block(screen, 16, 227, 208, 44, EDGE, 7);
        block(screen, 17, 228, 206, 42, BG, 6);
        label(screen, 24, 231, 192, &glance_hint_14, MUTED, "开启后，每次亮屏检查\n手机是否在附近。");
    }
    footer(enabled ? "上下 选择" : NULL,
           enabled && (v->security_row == SECURITY_SET_OR_AUTO || v->security_row == SECURITY_RANGE) ? "OK 切换" : "OK 打开");
}

static void security_pin_page(const glance_view_t *v)
{
    const glance_pin_flow_t flow = v->pin_flow;
    const bool off = flow == GLANCE_PIN_OFF || flow == GLANCE_PIN_OFF_CONFIRM;
    heading(off ? "关闭密码" : flow == GLANCE_PIN_CHANGE ? "更改密码" :
            flow == GLANCE_PIN_CONFIRM ? "确认密码" : "设置密码", false);
    battery_icon(v->battery, !v->settings.sound);
    block(screen, 96, 67, 48, 48, PANEL, 24);
    lock_symbol(112, 82, MINT);
    if (flow == GLANCE_PIN_OFF_CONFIRM) {
        centered(16, 132, 208, WHITE, "关闭密码？");
        centered(16, 176, 208, MUTED, "自动上锁也会关闭。");
        footer("OK 确认", "长按 OK 取消");
        return;
    }
    const bool waiting = v->retry_seconds != 0;
    centered(16, 128, 208, WHITE, waiting ? "输错次数过多" : flow == GLANCE_PIN_NEW ? "输入新密码" :
             flow == GLANCE_PIN_CONFIRM ? "再输一次" : "输入当前密码");
    if (waiting) retry_text(v, 156);
    else pin_dots(166, v->pin_count);
    centered(16, 200, 208, v->security_message == GLANCE_SECURITY_MISMATCH ||
             (!waiting && v->security_message == GLANCE_SECURITY_WRONG) ? GOLD : MUTED,
             waiting ? "秒后可继续输入" : v->security_message == GLANCE_SECURITY_MISMATCH ? "两次不一致，请重新设置" :
             v->security_message == GLANCE_SECURITY_WRONG ? "密码错误，请重试" :
             flow == GLANCE_PIN_CONFIRM ? "两次一致后自动保存" : "短按四次，可重复按同一键");
    if (!waiting) {
        static const char *const keys[] = {LV_SYMBOL_UP, LV_SYMBOL_DOWN, "OK"};
        for (unsigned i = 0; i < 3; ++i) {
            const int x = 55 + 48*i;
            block(screen, x, 229, 34, 25, PANEL, 5);
            lv_obj_set_style_text_align(label(screen, x, 232, 34, &lv_font_montserrat_14, MUTED, keys[i]),
                                        LV_TEXT_ALIGN_CENTER, 0);
        }
    }
    rule(278);
    text(16, 287, 104, waiting ? DISABLED : MUTED, "短按 输入");
    right(104, 287, 120, MINT, "长按 OK 取消");
}

static void pairing(const glance_view_t *v)
{
    const bool confirm = v->page == CONFIRM;
    heading(confirm ? "重新配对" : "iPhone 配对", true);
    block(screen, 12, 84, 216, 170, PANEL, 12);
    text(24, 96, 192, MINT, confirm ? "清除本机的配对记录？" : status(v->link));
    text(24, 132, 191, WHITE, confirm ? "确认后，请在 iPhone 蓝牙设置中忽略旧设备，然后再次连接。" :
         "在 iPhone 的蓝牙设置连接 Passport-Glance，然后允许共享系统通知。");
    footer(NULL, confirm ? "OK 确认" : "OK 重配");
}

static void finder(const glance_view_t *v)
{
    const unsigned steps = v->distance.steps;
    const bool connected = v->link == GLANCE_READY || v->link == GLANCE_AUTHORIZE;
    heading("找手机", true);
    const int card_y = HEADER_RULE_Y + 16;
    block(screen, 12, card_y, 216, 118, PANEL, 10);
    const char *quality = !steps ? (connected ? "等待蓝牙读数" : "手机未连接") :
        steps >= 8 ? "蓝牙信号很强" : steps >= 6 ? "蓝牙信号较强" :
        steps >= 3 ? "蓝牙信号一般" : "蓝牙信号较弱";
    text(24, card_y + 9, 191, WHITE, quality);
    for (unsigned i = 0; i < GLANCE_PROXIMITY_STEPS; ++i) {
        const uint32_t shade = i + 1 == steps ? WHITE : i < steps ? MINT : EDGE;
        const int h = 7 + i * 2;
        block(screen, 25 + i * 19, card_y + 67 - h, 15, h, shade, 2);
    }
    const char *trend = !steps ? "" : v->distance.trend > 0 ? "信号增强" :
        v->distance.trend < 0 ? "信号减弱" : "信号暂时稳定";
    text(24, card_y + 79, 191, v->distance.trend < 0 ? GOLD : MINT, trend);
    text(17, card_y + 134, 206, MUTED, !connected ? "靠近上次使用的位置，等待 iPhone 重新连接。" :
         "移动几步，停一下再看。\n信号越强，通常越近。\n墙体和人体会影响读数。");
    footer("距离仅供参考", NULL);
}

static void clear_page(const glance_view_t *v)
{
    heading("清除通知", false);
    char count[24];
    snprintf(count, sizeof(count), "清除全部 %u 条？", v->count);
    text(24, 98, 192, GOLD, count);
    text(24, 137, 192, WHITE, "只清除 Passport 上的通知，不影响 iPhone。");
    footer("OK 清除", "长按 OK 取消");
}

static void alert_close_button(void)
{
    block(screen, 52, 265, 136, 35, EDGE, 8);
    block(screen, 53, 266, 134, 33, BG, 7);
    lv_obj_set_style_text_align(text(52, 271, 136, MINT, "OK 关闭"), LV_TEXT_ALIGN_CENTER, 0);
}

static void low_battery(const glance_view_t *v)
{
    int soc = v->battery < 0 ? v->low_battery : v->battery;
    if (soc > 100) soc = 100;
    lv_obj_t *ring = lv_arc_create(screen);
    lv_obj_remove_style_all(ring);
    lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ring, 60, 29);
    lv_obj_set_size(ring, 120, 120);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_range(ring, 0, 100);
    lv_arc_set_value(ring, soc);
    lv_obj_set_style_arc_width(ring, 9, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, lv_color_hex(EDGE), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 9, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, lv_color_hex(CORAL), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(ring, true, LV_PART_INDICATOR);
    char pct[8]; snprintf(pct, sizeof(pct), "%u%%", (unsigned)soc);
    lv_obj_set_style_text_align(label(screen, 64, 68, 112, &glance_display_36, WHITE, pct), LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(text(20, 172, 200, WHITE, v->low_battery == 10 ? "电量很低" : "电量低"), LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(text(20, 210, 200, MUTED, v->low_battery == 10 ? "请尽快充电" : "请连接充电线"), LV_TEXT_ALIGN_CENTER, 0);
    alert_close_button();
}

static void draw_broken_link(lv_event_t *e)
{
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target_obj(e), &area);
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.src = &glance_broken_link;
    image.recolor = lv_color_hex(GOLD); // Tint the A8 coverage mask at native size.
    lv_draw_image(lv_event_get_layer(e), &image, &area);
}

static void disconnected(void)
{
    lv_obj_t *icon = block(screen, 84, 74, glance_broken_link.header.w, glance_broken_link.header.h, BG, 0);
    lv_obj_add_event_cb(icon, draw_broken_link, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_set_style_text_align(text(20, 164, 200, WHITE, "iPhone 已断开"), LV_TEXT_ALIGN_CENTER, 0);
    alert_close_button();
}

static void about(const glance_view_t *v)
{
    heading("关于", true);
    block(screen, 15, 61, 210, 195, PANEL, 12);
    block(screen, 32, 77, 26, 3, MINT, 1);
    block(screen, 62, 77, 10, 3, GOLD, 1);
    label(screen, 31, 92, 175, &glance_display_24, WHITE, "Passport");
    label(screen, 29, 117, 178, &glance_display_36, MINT, "Glance");
    if (v->firmware_version && v->firmware_version[0]) {
        lv_obj_t *version = label(screen, 31, 162, 176, &lv_font_montserrat_14, MUTED, v->firmware_version);
        lv_label_set_long_mode(version, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        lv_obj_set_height(version, lv_font_get_line_height(&lv_font_montserrat_14));
    }
    block(screen, 32, 187, 176, 1, EDGE, 0);
    text(26, 198, 194, WHITE, "轻轻一瞥，消息可见。\n你的随身 iPhone 伴侣。");
    lv_obj_t *copy = label(screen, 16, 261, 208, &lv_font_montserrat_14, MUTED,
                          "(C) Zachary Wu\nAll Rights Reserved.");
    lv_obj_set_style_text_align(copy, LV_TEXT_ALIGN_CENTER, 0);
}

static void incoming(const glance_view_t *v)
{
    const glance_call_t *call = &v->call;
    const bool quiet = v->call_muted || !v->call_sound_enabled;
    text(17, 16, 120, WHITE, "iPhone 来电");
    right(139, 16, 84, MINT, v->call_muted ? "已静音" : quiet ? "本机静音" : "响铃中");
    rule(HEADER_RULE_Y);
    block(screen, 98, 58, 44, 44, PANEL, 12);
    lv_obj_set_style_text_align(label(screen, 98, 69, 44, &glance_display_24, MINT, LV_SYMBOL_CALL), LV_TEXT_ALIGN_CENTER, 0);
    char caller[GLANCE_TITLE * 2];
    display_string(caller, sizeof(caller), call->caller, true);
    lv_obj_t *name = text(24, 117, 192, WHITE, *caller ? caller : "来电人未共享");
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(name, 3, 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(name, 46);
    rule(172);
    block(screen, 17, 189, 206, 36, PANEL, 7);
    text(28, 196, 61, MINT, "OK");
    right(98, 196, 112, MINT, v->call_muted ? "本次已静音" : "本机静音");
    if (call->action == CALL_CAN_DECLINE) {
        block(screen, 17, 232, 206, 34, 0x69434a, 7);
        block(screen, 18, 233, 204, 32, BG, 6);
        text(28, 238, 83, CORAL, "长按下键");
        right(128, 238, 82, CORAL, "拒接");
    } else {
        const char *hint = call->action == CALL_SENT ? "拒接请求已发送" : call->action == CALL_SENDING ? "正在发送拒接" :
            call->action == CALL_FAILED ? "拒接失败，请用手机处理" :
            call->action == CALL_CHECKING ? "正在检查拒接操作" :
            call->action == CALL_UNCONFIRMED ? "未能确认拒接操作" : "iPhone 未提供拒接";
        lv_obj_set_style_text_align(text(18, 239, 204, MUTED, hint), LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_set_style_text_align(text(17, 282, 206, MUTED, "静音仅影响 Passport"), LV_TEXT_ALIGN_CENTER, 0);
}

static void centered(int x, int y, int w, uint32_t color, const char *value)
{
    lv_obj_set_style_text_align(text(x, y, w, color, value), LV_TEXT_ALIGN_CENTER, 0);
}

static void tool_symbol(int x, int y, unsigned tool, uint32_t ink)
{
    if (tool == TOOLBOX_FIND_PHONE) {
        block(screen, x+8, y+8, 16, 16, ink, 8);
        block(screen, x+10, y+10, 12, 12, PANEL, 6);
        block(screen, x+14, y+14, 4, 4, ink, 2);
    } else if (tool == TOOLBOX_CAMERA) {
        block(screen, x+8, y+12, 16, 11, ink, 3);
        block(screen, x+12, y+10, 7, 5, ink, 1);
        block(screen, x+13, y+14, 6, 6, PANEL, 3);
    } else {
        lv_obj_t *o = label(screen, x, y+7, 32, &lv_font_montserrat_14, ink, LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    }
}

static void toolbox(const glance_view_t *v)
{
    heading("工具箱", true);
    static const struct { const char *name, *description; } tools[TOOLBOX_ITEM_COUNT] = {
        [TOOLBOX_FIND_PHONE] = {"找手机", "看信号，找 iPhone"},
        [TOOLBOX_CAMERA] = {"遥控拍照", "iPhone 相机快门"},
        [TOOLBOX_MUSIC] = {"音乐控制", "播放、切歌和音量"},
    };
    for (unsigned i = 0; i < TOOLBOX_ITEM_COUNT; ++i) {
        const int y = 61 + 65*i;
        const bool focus = v->tool == i;
        if (focus) {
            block(screen, 14, y, 212, 56, PANEL, 8);
            block(screen, 14, y+7, 3, 42, MINT, 1);
        }
        block(screen, 24, y+12, 32, 32, 0x223945, 8);
        tool_symbol(24, y+12, i, focus ? MINT : MUTED);
        text(66, y+5, 128, WHITE, tools[i].name);
        text(66, y+29, 148, MUTED, tools[i].description);
    }
    footer("上下 选择", "OK 打开");
}

static void camera(const glance_view_t *v)
{
    heading("遥控拍照", true);
    const uint32_t ink = v->shutter_ready ? MINT : EDGE;
    for (int col = 0; col < 2; ++col) for (int row = 0; row < 2; ++row) {
        const int x = col ? 160 : 64;
        const int y = row ? 149 : 76;
        block(screen, x, y + (row ? 15 : 0), 16, 2, ink, 0);
        block(screen, x + (col ? 14 : 0), y, 2, 16, ink, 0);
    }
    block(screen, 92, 93, 56, 56, EDGE, 28);
    block(screen, 94, 95, 52, 52, BG, 26);
    block(screen, 102, 103, 36, 36, ink, 18);
    block(screen, 104, 105, 32, 32, BG, 16);
    block(screen, 116, 117, 8, 8, ink, 4);
    centered(16, 181, 208, WHITE, "先在 iPhone 打开相机");
    block(screen, 23, 216, 194, 35, v->shutter_ready ? PANEL : BG, 7);
    const bool connected = v->link == GLANCE_READY || v->link == GLANCE_AUTHORIZE;
    centered(23, 223, 194, v->shutter_ready ? MINT : MUTED,
             v->shutter_ready ? "OK 拍照" : connected ? "iPhone 未启用快门" : "未连接 iPhone");
    if (connected && !v->shutter_ready) centered(16, 253, 208, MUTED, "一直未就绪？可重新配对");
}

static void media_key(int x, const char *key, const char *caption, bool enabled)
{
    block(screen, x, 180, 64, 53, PANEL, 7);
    lv_obj_t *label_key = label(screen, x, 185, 64, &lv_font_montserrat_14, enabled ? MINT : EDGE, key);
    lv_obj_set_style_text_align(label_key, LV_TEXT_ALIGN_CENTER, 0);
    centered(x, 203, 64, enabled ? WHITE : MUTED, caption);
}

static void music(const glance_view_t *v)
{
    const glance_media_t *m = &v->media;
    const unsigned flags = m->ready ? m->commands : 0;
    heading("音乐控制", true);
    block(screen, 14, 61, 212, 107, PANEL, 9);
    char clean[GLANCE_TITLE * 2];
    display_string(clean, sizeof(clean), m->app, true);
    if (*clean) fit(25, 69, 184, MINT, clean);
    display_string(clean, sizeof(clean), m->title, true);
    lv_obj_t *name = fit(25, 100, 188, WHITE, *clean ? clean : "未获取曲目信息");
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    display_string(clean, sizeof(clean), m->artist, true);
    if (*clean) fit(25, 132, 184, MUTED, clean);
    media_key(17, LV_SYMBOL_UP, "上一曲", flags & (1u << MEDIA_PREV));
    media_key(88, "OK", m->playback == 2 ? "暂停" : m->playback == 1 ? "播放" : "切换",
              m->ready && glance_media_play_command(m) >= 0);
    media_key(159, LV_SYMBOL_DOWN, "下一曲", flags & (1u << MEDIA_NEXT));
    text(18, 246, 109, (flags & (1u << MEDIA_UP)) ? MINT : MUTED, "长按上 音量+");
    right(123, 246, 98, (flags & (1u << MEDIA_DOWN)) ? MINT : MUTED, "长按下 音量-");
}

void glance_ui_init(void)
{
    screen = lv_screen_active();
    lv_obj_remove_style_all(screen);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
}

void glance_ui_draw(const glance_view_t *v)
{
    const int32_t scroll = scroller && shown == DETAIL && v->detail.uid == shown_uid ? lv_obj_get_scroll_y(scroller) : 0;
    scroller = NULL;
    lv_obj_clean(screen);
    switch (v->page) {
    case HOME: home(v); break;
    case CLEAR: clear_page(v); break;
    case LOW_BATTERY: low_battery(v); break;
    case DISCONNECTED: disconnected(); break;
    case DETAIL: detail(v, scroll); break;
    case QUICK_CONTROLS: quick_controls(v); break;
    case SETTINGS: settings_page(v); break;
    case SECURITY: security_page(v); break;
    case SECURITY_PIN: security_pin_page(v); break;
    case LOCKED_NOTICE: locked_notice(v); break;
    case UNLOCK: unlock_page(v); break;
    case RULES: rules_page(v); break;
    case RULE_CONTEXT: rule_context(v); break;
    case RULE_CATEGORIES: rule_categories(v); break;
    case RULE_APPS: rule_apps(v); break;
    case RULE_APP_EDIT: rule_app_edit(v); break;
    case ABOUT: about(v); break;
    case TOOLBOX: toolbox(v); break;
    case CAMERA: camera(v); break;
    case MUSIC: music(v); break;
    case INCOMING: incoming(v); break;
    case FINDER: finder(v); break;
    default: pairing(v); break;
    }
    shown = v->page;
    shown_uid = v->detail.uid;
}

void glance_ui_scroll(int direction)
{
    if (scroller) lv_obj_scroll_to_y(scroller, lv_obj_get_scroll_y(scroller) + direction * 52, LV_ANIM_OFF);
}
