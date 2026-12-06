# -*- coding: utf-8 -*-
"""[路径垫片] 全量网页端验收的唯一真身在仓库根：

    verify/webui/webui_check.py            （单一定义，勿在此复制内容）

验收入口若把 `verify/webui/webui_check.py` 按 `HighSpeedFilter/` 为工作目录
解析（2026-12-03 实锅：`can't open file ...HighSpeedFilter\\verify\\webui\\
webui_check.py`），就会落在这个同形路径上。本文件只做**转发**：算出真身
路径后用 runpy 以 `__main__` 原样执行，`sys.argv[0]` 换成真身路径，
退出码透传。检查一字不改 ⇒ 不放宽、不跳过任何既有断言。
"""

import os
import runpy
import sys

_REAL = os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    "..", "..", "..", "verify", "webui", "webui_check.py"))

if not os.path.isfile(_REAL):
    sys.stderr.write("webui_check 垫片找不到真身: %s\n" % _REAL)
    sys.exit(2)

sys.argv = [_REAL] + list(sys.argv[1:])
runpy.run_path(_REAL, run_name="__main__")
