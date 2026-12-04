/**
 * compose.config.js — A01 手机侧主体保护构图的**标定常量骨架**
 *
 * 本文件只定形状与写回位置，不含实现（构图实现属 T02 的 compose.js）。
 *
 * ⚠️ 标定状态：未标定。三个值全部为 null，T02 在用真实照片评测集
 * （横图 / 竖图 / 多人合照 / 边缘主体 / 宠物 / 低光 / 带 EXIF 旋转）
 * 逐张人工核验「主体完整」后写回具体数值与标定来源、日期。
 * G07 门禁会核对：常量带来源注释与日期，未写回不得合入。
 * 严禁在这里先填一个「看起来合理」的经验值 —— 那会被误当成评测结论。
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

/** 留边颜色（主体保护填充色）写回点：T02 用评测集选定后填写，如 '#000000' */
const PAD_COLOR = null

/** 主体置信门槛写回点：T02 用评测集统计后填写（0..1），低于此值走 contain 回退 */
const SUBJECT_MIN_CONF = null

const CALIBRATION = Object.freeze({
  source: '待 T02 用真实照片评测集标定后写回（G07 核对标定来源注释与日期）',
  date: null,
  calibrated: false
})

module.exports = {
  SUBJECT_WEIGHTS,
  PAD_COLOR,
  SUBJECT_MIN_CONF,
  CALIBRATION
}
