/**
 * compose.config.js — A01 手机侧主体保护构图的**标定常量骨架**
 *
 * 本文件只定形状与写回位置，不含实现（构图实现属 T02 的 compose.js）。
 *
 * ⚠️ 标定状态：
 *   - 显著区权重 / 主体置信门槛：**未标定**（null）。T02 用真实照片评测集
 *     （横图 / 竖图 / 多人合照 / 边缘主体 / 宠物 / 低光 / 带 EXIF 旋转）逐张
 *     人工核验「主体完整」后写回具体数值与标定来源、日期。G07 门禁会核对：
 *     常量带来源注释与日期，未写回不得宣称主体构图已验收。严禁先填一个
 *     「看起来合理」的经验值 —— 那会被误当成评测结论。
 *   - 留边色：**已定稿**（2026-12-07），按目标背景从设计规范 Token 派生，
 *     不属于评测结论，见下方注释。
 */

/**
 * 显著区权重写回点：T02 用评测集标定后填写。
 * ⚠️ 键名必须与 compose.js 实际消费的 WEIGHTS 维度一致（edge / contrast /
 * center），否则写回的值不会被读取、标定等于无效。旧骨架的
 * rule_of_thirds / face / pet 三个键 compose.js 从不读取，已移除；本项目
 * 不做人脸识别，face/pet 维度无来源，不得凭空标。
 */
const SUBJECT_WEIGHTS = Object.freeze({
  edge: null,
  contrast: null,
  center: null
})

/**
 * 留边色 —— **不走评测集标定，按目标背景派生**。
 *
 * 留边色不是「主体完整性」的评测结论，而是「这张图会被放到什么底色上」的
 * 确定性取值，因此从设计规范 Token 直接派生，不需要人工核验样本集：
 *   - L1（800×480，相框解码上屏）：`fr.bg = 0x000000`（相框端全屏底，设计规范
 *     V1.3 §2.3）。竖图两侧留黑 = 与整屏底融为一体，视觉上「没有边」；相框端
 *     本就深色底，纯白留边会在暗环境里变成一块 220px 宽的光板。
 *   - L2（320×192，小程序网格缩略 / 上传预览）：`bg-grouped #F2F2F7`（设计规范
 *     V1.3 §2.2）。小程序页底是浅色，黑边缩略图会读成「图片坏了」。
 *
 * 定稿：2026-12-07 用户拍板（此前两档都为 null，走 compose.js 内 '#FFFFFF' 兜底，
 * 真机竖图两侧出现刺眼白条）。改动只影响像素填充，不动构图几何、不裁切内容。
 */
const PAD_COLOR_FRAME = '#000000'
const PAD_COLOR_APP = '#F2F2F7'

/** 缺省留边色：调用方未显式指定时按「小程序浅色底」处理（主要调用面是小程序） */
const PAD_COLOR = PAD_COLOR_APP

/** 主体置信门槛写回点：T02 用评测集统计后填写（0..1），低于此值走 contain 回退 */
const SUBJECT_MIN_CONF = null

const CALIBRATION = Object.freeze({
  /**
   * 显著区权重 / 置信门槛仍是未标定（G07 门禁照旧：不得宣称主体构图已验收）。
   * 但 UI 已按用户拍板收敛为「用户只上传照片」，fill / manual 不再有入口，
   * 这两项在 V1.3 内不进入生产路径，待「填满」重新开放时再标定。
   */
  source: '显著区权重与置信门槛待 T02 评测集标定；留边色已按设计规范 Token 派生',
  date: null,
  calibrated: false
})

module.exports = {
  SUBJECT_WEIGHTS,
  PAD_COLOR,
  PAD_COLOR_FRAME,
  PAD_COLOR_APP,
  SUBJECT_MIN_CONF,
  CALIBRATION
}
