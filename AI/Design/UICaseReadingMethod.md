# Papillon Lumi UI 案例读取方法

日期：2026-08-22  
用途：把大量优秀 UI 案例转化为 Papillon Lumi 可执行的设计知识

## 1. 为什么要大量读案例

Papillon Lumi 的界面不能只靠一次灵感完成。它同时包含：

- 手机端触控
- BLE 连接和状态反馈
- 真实灯效控制
- 蝴蝶硬件仿真
- 温湿度环境感知
- 校准与调试留痕
- 产品品牌气质

大量读取优秀案例的目的，是训练判断力：知道哪些元素让界面更清晰，哪些只是看起来热闹，哪些视觉语言适合 Papillon Lumi，哪些会把它带回普通调试面板。

## 2. 每个案例只读八件事

每看到一个优秀案例，记录：

| 字段 | 记录内容 |
| --- | --- |
| 来源 | Figma、Dribbble、Mobbin、Awwwards、Pinterest、Behance、真实 App 等 |
| 类型 | 仪表盘、控制器、智能硬件、健康数据、音乐/灯效、作品展示等 |
| 主任务 | 用户打开页面最想完成什么 |
| 第一焦点 | 眯眼看屏幕时最先看到什么 |
| 信息层级 | 重要信息如何分组、排序、弱化 |
| 控件关系 | 控件是否靠近它影响的对象 |
| 反馈方式 | 点击、拖动、切换、加载、成功、失败如何反馈 |
| 可借鉴点 | 只记录能服务 Papillon Lumi 的部分 |

每个案例还要补一句：

```text
不适合照搬的地方：
```

这句很重要，避免优秀案例变成盲目拼贴。

## 3. 第一批案例池

优先读取这些方向：

### 产品级设计系统

- Figma Design System Examples
- Apple Human Interface Guidelines
- Material Design 3
- Shopify Polaris
- IBM Carbon
- Atlassian Design System
- Ant Design Mobile
- TDesign MiniProgram
- WeUI

学习重点：

- 组件一致性
- 间距和层级
- 状态反馈
- 可访问性
- 文案克制

### 移动端真实流程

- Mobbin 移动端 App flows
- Baymard Mobile App UX benchmark
- Figma Mobile UI Kit
- iOS / Android UI kits

学习重点：

- 首屏任务聚焦
- 单手触控尺度
- 操作路径长度
- 异常状态处理
- 表单和校准输入体验

### 视觉灵感和情绪板

- Dribbble dashboard / product icon / mobile app dashboard
- Behance mobile app dashboard projects
- Awwwards mobile interactions
- Pinterest UI moodboards

学习重点：

- 视觉节奏
- 图形语言
- 色彩比例
- 卡片密度
- 微动效表达

注意：这类站点只提炼视觉语言，不直接复制布局。

### 教程和设计判断

- Figma UI design principles
- Learn UI Design Blog
- Coursera UI design
- Blush UI design guide
- Wikipedia User Interface Design

学习重点：

- 可用性
- 视觉层级
- 邻近性
- 对比
- 一致性
- 作品叙事

## 4. Papillon Lumi 的筛选标准

一个案例只有满足下面至少一条，才进入 Papillon Lumi 参考库：

- 能让光翼仿真更像真实产品。
- 能让颜色和亮度控制更聚合。
- 能让连接和同步状态更明确。
- 能让温湿度更自然地融入界面。
- 能让校准更清爽但不丢功能。
- 能让日志存在但不打扰。
- 能形成 Papillon Lumi 独有的品牌语言。

如果只是流行、漂亮、炫，不进入主界面。

## 5. 案例记录模板

```text
案例名称：
来源链接：
类型：
主任务：
第一焦点：
信息层级：
控件关系：
反馈方式：
视觉语言：
可借鉴点：
不适合照搬的地方：
Papillon Lumi 可落地方向：
```

## 6. 批量阅读节奏

建议每轮读取 10-20 个案例，分三步处理：

```text
快速扫图 -> 挑出 3-5 个强相关案例 -> 深读结构和交互 -> 写入设计档案
```

每一轮只输出少量高质量结论，不堆链接。

## 7. 与版本归档结合

每次 UI 版本归档时记录：

- 本轮参考了哪些案例方向。
- 提炼出的设计原则是什么。
- 实际改了哪些界面。
- 真机截图反馈是什么。
- 下一轮需要继续验证什么。

这样 Papillon Lumi 的 Git 历史、设计文档和截图反馈会逐步形成完整作品档案。
