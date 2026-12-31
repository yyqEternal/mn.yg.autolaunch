// =====================================================================
// autolaunch_scan.js —— Maye Nano Script 定时扫描版（不用插件时的替代方案）
// 触发方式：Maye Nano 任务计划，每 10 分钟执行一次本脚本（一次性任务）
// 设计原则：短命实例——跑完立即 mn.exit()，绝无常驻循环
//
// ⚠ 已知限制（必须先读）：
//   1. Script API 没有"添加项目"接口（RunItem 只能运行已有项目），
//      所以本脚本只能【弹窗提醒你手动拖入】，无法自动收录
//   2. FindFile 的返回结构（array WIN32_FIND_DATA）官方文档未给字段说明，
//      下面的取值方式需要按实际返回微调（先跑一次 MsgBox 看结构）
// =====================================================================

var WATCH = 'D:\\Software_Toolkit';
var SNAP  = WATCH + '\\01_System_Tools\\MayeNano\\plugin\\mn.yg.autolaunch\\script_snap.txt';

// ---- 第 1 步：廉价预检。只扫第一层目录+顶层 exe 拼签名，与上次快照比对 ----
// 绝大多数触发走到这里就退出，不做全树扫描，零额外开销
var top = mn.FindFile(WATCH + '\\*');
var sig = '';
for (var i = 0; i < top.length; i++) {
    // 返回元素结构未知：先假设可取 name/isDir 字段，实际跑一次确认
    sig += top[i].name + '|';
}
var last = mn.ReadFile(SNAP);
if (sig == last && last != '') {
    mn.exit();          // 监听范围无变化：立即退出，本次占用 < 1 秒
}

// ---- 第 2 步：有变化才做深层扫描，并与"已见"底账比对，找出新 exe ----
// 注意：FindFile 通配符是逐层的，6 层深度需要循环拼接，这里示例扫到第 3 层
var seen = {};
var seenFile = mn.ReadFile(SNAP + '.seen');
if (seenFile != '') {
    var lines = seenFile.split('\n');
    for (var i = 0; i < lines.length; i++) seen[lines[i]] = 1;
}
var fresh = [];
// 分层扫描（示例：前 3 层）。层数越深、单次成本越高
var l1 = mn.FindFile(WATCH + '\\*');
// ……（按 FindFile 实际返回结构逐层展开，此处省略，跑通第 1 步后补全）

// ---- 第 3 步：有新软件就提醒（Script 无法自动加项目） ----
if (fresh.length > 0) {
    var msg = '';
    for (var i = 0; i < fresh.length && i < 10; i++) msg += fresh[i] + '\n';
    mn.MsgBox('发现新软件，请手动拖入 Maye Nano：\n' + msg, '自动收录提醒');
}

// ---- 第 4 步：写回快照底账，立即退出 ----
mn.WriteFile(SNAP, sig);
mn.exit();              // 必须：否则脚本实例常驻内存（官方文档明确警告）
