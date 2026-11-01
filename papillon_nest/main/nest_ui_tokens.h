/* SPDX-License-Identifier: PROPRIETARY
 * nest_ui_tokens.h —— Nest 终端设计体系 token（颜色 / 字号 / 间距 / 圆角 / 时长）
 *
 * 设计体系文档：docs/design/Nest_UI_DesignSystem_V1_2026-11-01.md
 *
 * 这是**纯常量**头文件：不含任何状态、不含函数实现、不引用 LVGL 之外的东西，
 * 可被 L3 任意 UI 文件包含而不违反 AGENTS.md §3 的分层（它本身不依赖任何层）。
 *
 * 使用约定
 * --------
 * 1. 值 = 现有代码里已在用的值。引用这里的 token 不会改变任何像素；
 *    想改视觉，先在 T53 风格的决策文档里定，再统一改这里一处。
 * 2. 颜色必须写成 lv_color_hex(NEST_UI_C_*)，不要在调用点再写裸 hex。
 * 3. 中文字只能是 16 px（nest_font_16 单文件 2.92 MB，没有预算再开一个全字集
 *    字号；按 scripts/gen_nest_font_32.sh 的办法做子集例外）。
 * 4. 每个 token 注释里的「来源」是它首次落地时现网代码的位置，改动前请回看。
 *
 *  forthcoming：P1 落地后 nest_wifi_ui.c / nest_ota_ui.c 里的同名私有宏会被
 *  这里取代（wifi_ui 本身是 AGENTS.md §3.3 的待删旧配网残留，不先行迁移）。
 */
#ifndef NEST_UI_TOKENS_H
#define NEST_UI_TOKENS_H

#include "lvgl.h"

/* 自定义字库不在任何头文件里声明过 —— 各 UI 文件此前都自己写一行 extern。把它们集中在
 * 这里，token 才能在任意包含本文件的 TU 里直接取地址。真正的符号在
 * assets/nest_font_16.c（2.92 MB）/ assets/nest_font_32.c / assets/nest_font_planet_20.c，
 * 之所以必须分 TU 引入，是因为 lv_font_conv 产出的符号同名（见 nest_font_16_loader.c）。 */
extern const lv_font_t nest_font_16;
extern const lv_font_t nest_font_32;
extern const lv_font_t nest_font_planet_20;

#ifdef __cplusplus
extern "C" {
#endif

/* =====================================================================
 * 1. 颜色  (NEST_UI_C_*)
 *    对比度按 WCAG 2.2 相对亮度公式实测，基准底色 C_BG_BASE。
 * ===================================================================== */

/* ---- 背景层级 ---- */

/** 世界底色。来源 nest_ui.c:680 NEST_UI_WORLD_BG_COLOR —— 全屏 5 个 world 的公共底 */
#define NEST_UI_C_BG_BASE 0x04060A
/** 面板 / 卡片浮起层。来源 nest_wifi_ui.c:73 WF_COLOR_PANEL（== nest_ota_ui.c:44） */
#define NEST_UI_C_BG_SURFACE 0x0B0F16
/** 按钮填充。来源 nest_wifi_ui.c:72 WF_COLOR_BUTTON；
 *  注意：相对 C_BG_SURFACE 仅 1.35:1，边界弱 —— 补强靠描边而非加亮，见 NEST_UI_C_STROKE */
#define NEST_UI_C_BG_RAISED 0x232B38

/* ---- 文字 / 图标墨色 ---- */

/** 主文字。来源 nest_ui.c 正文通用值；17.25:1 @BG */
#define NEST_UI_C_INK_PRIMARY 0xE8EDF5
/** 副文字。来源 nest_music.c:242（music 页 ARTIST/TIME 原值）；7.76:1 @BG。
 *  2026-11-01 决策 B：系统面板的副文字也并到这里（原值 0x8A93A3，6.55:1，已废）。 */
#define NEST_UI_C_INK_SECONDARY 0x9E9EB8
/** 品牌雪白。来源 nest_ui.c:84 NEST_UI_WIFI_WHITE，等价设计规格里的 `--nest-snow`
 *  （docs/design/PapillonNestInviteDensityV1/design-tokens.md:743、PapillonNestV0
 *  DesignSpec「已连接 / 家族基色退化」）。
 *  2026-11-01 决策 B 的另一半：**不并入 C_INK_PRIMARY**。V1 初稿把它当成「同一角色的
 *  第二个白」，是判断错误 —— 它是有名字的品牌色（雪白），承担「已连接 / 节气雪 /
 *  空位虚线」等角色，与「正文墨白」不是一回事。合并会顺手改掉整个设计语言的雪白。
 *  保留独立 token，18.97:1 @BG。 */
#define NEST_UI_C_SNOW 0xF1FAEE
/** 图标占位（Wi-Fi 空态灰）。来源 nest_ui.c:83 NEST_UI_WIFI_GREY；3.75:1 @BG。
 *  仅用于图形对象（≥3:1 即可），**不要**拿它渲染文字。 */
#define NEST_UI_C_INK_MUTED 0x6A6A6A
/** 禁用 / 占位文字。新增；3.30:1 @BG —— 只承载非关键信息 */
#define NEST_UI_C_INK_DISABLED 0x5A6270
/** 峰值高亮。来源 nest_music.c:246 BAR_COLOR3 */
#define NEST_UI_C_PEAK 0xFFFFFF

/* ---- 语义色 ---- */

/** 强调 / 配网窗口。来源 nest_ui.c:90 NEST_UI_WIFI_AMBER；8.73:1 @BG。
 *  手册 §2.3/H5-a：它是「配网窗口开着」的唯一指示，**必须恒亮**（呼吸会被读成 idle）。 */
#define NEST_UI_C_ACCENT 0xFF8C2B
/** 成功。新增；13.19:1 @BG */
#define NEST_UI_C_POSITIVE 0x6EE7A8
/** 警告。新增；12.62:1 @BG */
#define NEST_UI_C_WARN 0xFFC24B
/** 错误 / 失败。来源 nest_ui.c:91 NEST_UI_WIFI_BANG_COLOR；4.65:1 @BG
 *  —— 刚好过 AA，小字场景别再压暗。配套的红色感叹号另有 1 Hz 闪烁做第二通道。 */
#define NEST_UI_C_DANGER 0xE52F42

/* ---- 描边 ---- */

/** 按钮描边。相对 C_BG_SURFACE 3.01:1（UI 组件边界需 ≥3:1，按钮填充本身只有
 *  1.35:1，靠它把边界立起来）。2026-11-01 决策 A 通过，1 px 实线。 */
#define NEST_UI_C_STROKE 0x55606F
#define NEST_UI_STROKE_W 1

/* =====================================================================
 * 2. 字号  (NEST_UI_T_*)
 *    现役资源全部列在这里；新增全字集中文字号需要 ~3 MB flash，不可行。
 *    字符集规则：含中文 -> T_BODY_CJK；纯 ASCII/数字 -> montserrat。
 * ===================================================================== */

#define NEST_UI_T_DISPLAY (&lv_font_montserrat_24)   /* 表盘数字 / 单一主焦点 */
#define NEST_UI_T_TITLE (&lv_font_montserrat_20)     /* 区块标题、日期 */
#define NEST_UI_T_BODY (&lv_font_montserrat_14)      /* ASCII 正文 / 列表 / 按钮 */
#define NEST_UI_T_BODY_CJK (&nest_font_16)           /* 含中文的一切（2.92 MB 字库） */
#define NEST_UI_T_PLANET (&nest_font_planet_20)      /* COSMOS 行星标签，自带色 */
#define NEST_UI_T_TERM (&nest_font_32)               /* NATURE 节气（30 字子集） */

/** 最小可读字号 —— 低于此不承载文本 */
#define NEST_UI_TEXT_MIN_PX 14

/* =====================================================================
 * 3. 间距  (NEST_UI_S_*) —— 4 px 基线
 * ===================================================================== */

#define NEST_UI_S_1 4   /* 图标与文字最小间隙 */
#define NEST_UI_S_2 8   /* 控件内边距最小档 */
#define NEST_UI_S_3 12  /* 相关元素组间距 */
#define NEST_UI_S_4 16  /* 卡内标准间距 */
#define NEST_UI_S_5 20  /* 组间距 */
#define NEST_UI_S_6 24  /* 区块间距 */
#define NEST_UI_S_8 32  /* 大分区 / 最小触控边距 */
#define NEST_UI_S_10 40 /* Hero 区块 */

/* =====================================================================
 * 4. 圆角  (NEST_UI_R_*)
 * ===================================================================== */

#define NEST_UI_R_SM 8                  /* 小徽章 */
#define NEST_UI_R_MD 12                 /* 按钮 */
#define NEST_UI_R_LG 16                 /* 卡片 */
#define NEST_UI_R_XL 22                 /* 浮层面板（nest_wifi_ui.c:30 现值） */
#define NEST_UI_R_FULL LV_RADIUS_CIRCLE /* 圆屏装饰/圆环 */

/* =====================================================================
 * 5. 圆屏几何  (NEST_UI_GEO_*)
 *    圆心 (180,180)，物理半径 180，安全半径 168。
 *    可用半宽 half_width(y) = sqrt(180^2 - (y-180)^2)：
 *        y=196 -> 179    y=244 -> 168    y=284 -> 147
 *        y=300 -> 134    y=326 -> 105    y=332 ->  96    y=341 ->  80
 *    规则：可点元素的外接矩形必须完整落在上述范围内；只有纯装饰可以溢出到 180。
 * ===================================================================== */

#define NEST_UI_GEO_H_RES 360
#define NEST_UI_GEO_V_RES 360
#define NEST_UI_GEO_CX 180
#define NEST_UI_GEO_CY 180
#define NEST_UI_GEO_R_PHYSICAL 180
/** 安全半径。来源 nest_rhythm_layout.h:48-59 SAFE_RADIUS_PX（rhythem 页私有量提升为全局） */
#define NEST_UI_GEO_R_SAFE 168
/** 最小触控目标。现状 MUSIC 三键是 r=17/15 的命中圆（34/30 px），低于此值，
 *  已有缓解手段是展成 44 px 条带（nest_music.c:138）—— 见 V1 文档 §7 */
#define NEST_UI_GEO_TOUCH_MIN 44

/* =====================================================================
 * 6. 动效时长  (NEST_UI_D_*) 与状态不透明度  (NEST_UI_A_*)
 *    只动画 transform 与 opacity：LVGL 改 position/size 会触发重排 + 整屏重绘，
 *    直接吃掉 RHYTHM 的 +15% 重绘预算。
 * ===================================================================== */

#define NEST_UI_D_INSTANT 80   /* CONFIG_LV_THEME_DEFAULT_TRANSITION_TIME 现值 */
#define NEST_UI_D_FAST 120     /* 按下反馈 */
#define NEST_UI_D_BASE 200     /* 常规过渡 */
#define NEST_UI_D_SLOW 400     /* nest_ui.c:97 NEST_UI_SCREENSAVER_FADE_MS */
#define NEST_UI_D_TOAST 1400   /* nest_ui.c:71 NEST_UI_TOAST_MS */

#define NEST_UI_A_DISABLED LV_OPA_40 /* 禁用态整元件降透明 */
#define NEST_UI_A_PRESS LV_OPA_90    /* 按下瞬时反馈 */
#define NEST_UI_A_GHOST LV_OPA_60    /* 次要 / 幽灵按钮底色 */

#ifdef __cplusplus
}
#endif

#endif /* NEST_UI_TOKENS_H */
