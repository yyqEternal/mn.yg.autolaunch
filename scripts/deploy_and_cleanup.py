# -*- coding: utf-8 -*-
# 部署与数据维护脚本：把本仓库构建的 DLL 部署到 Maye Nano 插件目录
# 前置条件：Maye Nano 必须已退出（脚本会自检）
#
# 用法：
#   python deploy_and_cleanup.py            # 部署 DLL
#   修改下面 CONFIG 区的路径以匹配你的安装位置
#
# 可选：把需要从 seen.txt 移除的路径加进 CLEAN_SEEN_LINES（例如调试时
# 被跳过、需要重新检测的 exe——注意也会从 MDB.json 删除对应条目）
import io, json, os, shutil, subprocess, sys

# ---------------- CONFIG ----------------
MAYE_DIR   = r'D:\Software_Toolkit\01_System_Tools\MayeNano'   # Maye Nano 安装目录
WS_DLL     = r'.\mn.yg.autolaunch.dll'                          # 本仓库构建的 DLL（相对本脚本）
PLUGIN_ID  = 'mn.yg.autolaunch'
CLEAN_SEEN_LINES = []                                          # 例：[r'd:\software_toolkit\01_system_tools\foo.exe']
# ----------------------------------------

BASE   = MAYE_DIR
PLUGIN = os.path.join(MAYE_DIR, 'plugin', PLUGIN_ID)

def fail(msg):
    print('[FAIL]', msg); sys.exit(1)

# 0) 确认进程已退出
r = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq Maye Nano.exe', '/NH'],
                   capture_output=True).stdout.decode('gbk', errors='replace')
if 'Maye Nano.exe' in r:
    fail('Maye Nano is still running, exit it first')

# 1) 部署 DLL（备份旧版）
ws_dll = os.path.abspath(WS_DLL)
if not os.path.exists(ws_dll): fail('build output not found: ' + ws_dll)
bak = os.path.join(PLUGIN, PLUGIN_ID + '.dll.bak-auto')
shutil.copy2(os.path.join(PLUGIN, PLUGIN_ID + '.dll'), bak)
shutil.copy2(ws_dll, os.path.join(PLUGIN, PLUGIN_ID + '.dll'))
same = open(os.path.join(PLUGIN, PLUGIN_ID + '.dll'), 'rb').read() == open(ws_dll, 'rb').read()
print('[DLL] deployed, identical to build:', same, '| old saved to', os.path.basename(bak))
if not same: fail('deployed dll differs from build')

# 2) 可选：从 seen.txt / MDB.json 移除指定条目（默认无）
if CLEAN_SEEN_LINES:
    clean = set(x.lower() for x in CLEAN_SEEN_LINES)
    sp = os.path.join(PLUGIN, 'seen.txt')
    shutil.copy2(sp, sp + '.bak-auto')
    lines = [l for l in io.open(sp, 'rb').read().decode('utf-8').split('\n') if l]
    keep = [l for l in lines if l.rstrip('\r').lower() not in clean]
    io.open(sp, 'wb').write(('\n'.join(keep) + '\n').encode('utf-8'))
    print('[SEEN]', len(lines), '->', len(keep), 'removed', len(lines) - len(keep))
    db = os.path.join(BASE, 'MDB.json')
    shutil.copy2(db, db + '.bak-auto')
    d = json.load(open(db, encoding='utf-8'))
    removed = [0]
    def clean_node(xs):
        out = []
        for v in xs:
            w = v[1] if isinstance(v, list) and len(v) == 2 and isinstance(v[1], dict) else v
            if isinstance(w, dict):
                u = (w.get('uri') or w.get('path') or '').lower()
                if u in clean:
                    removed[0] += 1
                    continue
                if 'item' in w:
                    it = w['item']
                    w['item'] = clean_node(it if isinstance(it, list) else list(it.values()))
            out.append(v)
        return out
    it = d.get('item', [])
    d['item'] = clean_node(it if isinstance(it, list) else list(it.values()))
    io.open(db, 'wb').write(json.dumps(d, ensure_ascii=False, separators=(',', ':')).encode('utf-8'))
    print('[MDB] removed entries:', removed[0])

print('[DONE] start Maye Nano to verify')
