#include "glance_ui.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(glance_font);
LV_FONT_DECLARE(glance_display_24);
LV_FONT_DECLARE(glance_display_36);
extern const lv_image_dsc_t glance_broken_link;
#define BG 0x09171F
#define PANEL 0x142932
#define EDGE 0x354B54
#define WHITE 0xFFF8EB
#define MUTED 0xD4DFDF
#define MINT 0xA4EECF
#define GOLD 0xFFC480
#define CORAL 0xFF716A
#define CHARSET_HINT "当前通知字符集\n无法显示，请到手机查看"

static lv_obj_t *screen, *scroller;
static enum glance_page shown;
static uint32_t shown_uid;
static const char *const settings[SETTING_COUNT] = {
    [SOUND] = "静音模式", [RINGTONE] = "铃声", [VOLUME] = "提示音量",
    [DISCONNECT_ALERT] = "断连提醒", [DISCONNECT_SOUND] = "断连提示音",
    [BRIGHTNESS] = "屏幕亮度", [TIMEOUT] = "自动熄屏", [LIMIT] = "保留上限", [WAKE] = "通知亮屏",
    [HIDE_WAKE_BODY] = "亮屏隐藏正文", [PREVIEW] = "首页预览", [PAIR] = "iPhone 配对", [OPEN_ABOUT] = "关于",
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

static void home_footer(const glance_view_t *v, bool hidden)
{
    rule(255);
    if (v->resume_on_key) {
        right(125, 261, 99, MINT, "按键 返回");
        return;
    }
    text(16, 261, 111, MUTED, "上下 浏览");
    if (v->count) right(125, 261, 99, MINT, hidden ? "OK 显示" : "OK 详情");
    text(16, 285, 38, MUTED, "长按");
    label(screen, 57, 290, 13, &lv_font_montserrat_14, MUTED, LV_SYMBOL_UP);
    text(70, 285, 37, MUTED, "清除");
    block(screen, 108, 286, 1, 18, EDGE, 0);
    label(screen, 112, 289, 24, &lv_font_montserrat_14, MUTED, "OK");
    text(137, 285, 36, MUTED, "设置");
    block(screen, 173, 286, 1, 18, EDGE, 0);
    label(screen, 178, 289, 13, &lv_font_montserrat_14, MUTED, LV_SYMBOL_DOWN);
    text(187, 285, 40, MUTED, "工具");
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
    const uint32_t ink = soc >= 0 && soc <= 20 ? CORAL : MUTED;
    block(screen, 192, 19, 27, 15, ink, 4);
    block(screen, 194, 21, 23, 11, BG, 2);
    block(screen, 219, 23, 3, 7, ink, 1);
    unsigned segments = soc < 0 ? 0 : soc >= 90 ? 4 : soc > 50 ? 3 : soc > 20 ? 2 : 1;
    for (unsigned i = 0; i < segments; ++i) block(screen, 196 + 5*i, 23, 4, 7, ink, 1);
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
    switch (type) {
    case 1: case 2: case 3: return "来电";
    case 4: return "社交";
    case 5: return "日历";
    case 6: return "邮件";
    case 9: return "健康";
    default: return "通知";
    }
}

static const char *category_symbol(uint8_t type)
{
    switch (type) {
    case 1: case 2: case 3: return LV_SYMBOL_CALL;
    case 5: return LV_SYMBOL_LIST;
    case 6: return LV_SYMBOL_ENVELOPE;
    case 9: return LV_SYMBOL_PLUS;
    default: return LV_SYMBOL_BELL;
    }
}

enum { NOTICE_ICON_SIZE = 32 };

static void icon(int x, int y, const glance_notice_t *notice)
{
    const uint8_t type = notice->category;
    const uint32_t bg = notice->unread ? 0x474031 : 0x243D46;
    const uint32_t ink = notice->unread ? GOLD : MINT;
    block(screen, x, y, NOTICE_ICON_SIZE, NOTICE_ICON_SIZE, bg, 8);
    if (type == 4 || !strcmp(notice->app, "com.tencent.xin") || !strcmp(notice->app, "com.apple.MobileSMS")) {
        block(screen, x+7, y+8, 18, 13, ink, 4);
        block(screen, x+9, y+19, 4, 5, ink, 1);
        for (int i = 0; i < 3; ++i) block(screen, x+10+5*i, y+13, 2, 2, bg, 1);
        return;
    }
    lv_obj_t *o = label(screen, x, y+7, NOTICE_ICON_SIZE, &lv_font_montserrat_14, ink, category_symbol(type));
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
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

static void home(const glance_view_t *v)
{
    char tmp[32];
    status_strip(v);
    block(screen, 12, 56, 216, 192, PANEL, 10);
    block(screen, 12, 68, 3, 21, v->detail.unread ? GOLD : MINT, 1);
    text(24, 65, 98, WHITE, "通知");
    if (v->count) snprintf(tmp, sizeof(tmp), "%u / %u", v->selected + 1, v->count);
    else snprintf(tmp, sizeof(tmp), "—");
    right(151, 65, 65, MUTED, tmp);
    block(screen, 24, 94, 192, 1, EDGE, 0);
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
        icon(25, center_y - NOTICE_ICON_SIZE / 2, &v->detail);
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
    icon(16, 66, &v->detail);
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
}

static void settings_page(const glance_view_t *v)
{
    heading("设置", true);
    char timeout[24], limit[24];
    if (v->settings.timeout) snprintf(timeout, sizeof(timeout), "%u 秒", v->settings.timeout);
    else snprintf(timeout, sizeof(timeout), "常亮");
    snprintf(limit, sizeof(limit), "%u 条", v->settings.limit);
    const char *const rings[GLANCE_TONE_COUNT] = {"松木", "木语", "微光"};
    const char *const levels[GLANCE_BRIGHTNESS_COUNT] = {"低", "中", "高", "最高"};
    const char *values[SETTING_COUNT] = {
        [SOUND] = v->settings.sound ? "关" : "开", [RINGTONE] = rings[v->settings.ringtone],
        [VOLUME] = levels[v->settings.volume], [BRIGHTNESS] = levels[v->settings.brightness],
        [DISCONNECT_ALERT] = v->settings.disconnect_alert ? "开" : "关",
        [DISCONNECT_SOUND] = v->settings.disconnect_sound ? "开" : "关",
        [TIMEOUT] = timeout, [LIMIT] = limit, [WAKE] = v->settings.wake ? "开" : "关",
        [HIDE_WAKE_BODY] = v->settings.hide_wake_body ? "开" : "关",
        [PREVIEW] = v->settings.preview ? "完整" : "仅来源", [PAIR] = ">", [OPEN_ABOUT] = ">",
    };
    enum { VISIBLE_SETTINGS = 7 };
    const unsigned first = v->setting < VISIBLE_SETTINGS ? 0 : v->setting + 1 - VISIBLE_SETTINGS;
    for (unsigned i = first; i < first + VISIBLE_SETTINGS && i < SETTING_COUNT; ++i) {
        int y = 60 + 31*(i-first);
        if (v->setting == i) {
            block(screen, 12, y, 216, 29, PANEL, 6);
            block(screen, 13, y+5, 3, 19, MINT, 1);
        }
        const bool enabled = glance_setting_enabled(&v->settings, i);
        text(23, y+4, 128, enabled ? WHITE : 0x829398, settings[i]);
        right(140, y+4, 77, enabled ? MINT : 0x829398, values[i]);
    }
    footer(v->save_failed ? "保存失败" : "上下 选择",
           (v->setting == PAIR || v->setting == OPEN_ABOUT) ? "OK 打开" : "OK 切换");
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
    if (tool == 0) {
        block(screen, x+8, y+8, 16, 16, ink, 8);
        block(screen, x+10, y+10, 12, 12, PANEL, 6);
        block(screen, x+14, y+14, 4, 4, ink, 2);
    } else if (tool == 1) {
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
    static const char *const names[] = {"找手机", "遥控拍照", "音乐控制"};
    static const char *const descriptions[] = {"看信号，找 iPhone", "iPhone 相机快门", "播放、切歌和音量"};
    for (unsigned i = 0; i < 3; ++i) {
        const int y = 61 + 65*i;
        const bool focus = v->tool == i;
        if (focus) {
            block(screen, 14, y, 212, 56, PANEL, 8);
            block(screen, 14, y+9, 3, 38, MINT, 1);
        }
        block(screen, 24, y+12, 32, 32, 0x223945, 8);
        tool_symbol(24, y+12, i, focus ? MINT : MUTED);
        text(66, y+5, 128, WHITE, names[i]);
        text(66, y+29, 148, MUTED, descriptions[i]);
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
    case SETTINGS: settings_page(v); break;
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
