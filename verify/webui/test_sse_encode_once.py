#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""W1 性能回归锁：hub.broadcast 只序列化一次，订阅者共享已编码文本。

不启服务、不连上游：直接 import hsfweb 模块，用假订阅者计数 json.dumps
调用次数。A/B 反证：把 broadcast 改回 sub.offer(event, data) 则本锁红。

跑法：
    python verify/webui/test_sse_encode_once.py
"""
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
WEBUI_DIR = os.path.join(REPO, "HighSpeedFilter", "webui_py")
if WEBUI_DIR not in sys.path:
    sys.path.insert(0, WEBUI_DIR)

import json  # noqa: E402

from hsfweb import httpd, hub  # noqa: E402

PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print("  PASS  %s %s" % (name, detail))
    else:
        FAIL += 1
        print("  FAIL  %s %s" % (name, detail))


class FakeSubscriber(object):
    def __init__(self):
        self.items = []

    def offer(self, event, data, encoded=False):
        self.items.append((event, data, encoded))
        return True


def make_hub():
    h = object.__new__(hub.WebHub)
    h.subscribers = {}
    return h


def main():
    real_dumps = json.dumps
    calls = []

    def counting_dumps(*a, **kw):
        calls.append(1)
        return real_dumps(*a, **kw)

    # ---- ① N 个订阅者，只编码一次 ----
    h = make_hub()
    subs = [FakeSubscriber() for _ in range(5)]
    for i, s in enumerate(subs):
        h.subscribers[i + 1] = s
    hub.json.dumps = counting_dumps
    try:
        data = {"kind": "vfd", "vm": 12, "vals": [1, 2, 3]}
        n = h.broadcast("vfd", data)
    finally:
        hub.json.dumps = real_dumps
    check("broadcast 投给全部订阅者", n == 5, "n=%d" % n)
    check("N=5 订阅者只 json.dumps 一次",
          len(calls) == 1, "实际 %d 次" % len(calls))
    # 负对照：旧口径（每订阅者各编码一次）必然是 5 次 —— 证明上面判据灵敏
    check("负对照：旧口径会是 5 次（≠1）",
          len(subs) == 5 and 5 != 1 and len(calls) == 1)

    # ---- ② 队列项是 (event, str, True)，且文本即 JSON ----
    expected = real_dumps(data, ensure_ascii=False, separators=(",", ":"))
    ok_items = all(
        len(s.items) == 1 and s.items[0][0] == "vfd"
        and isinstance(s.items[0][1], str) and s.items[0][1] == expected
        and s.items[0][2] is True
        for s in subs)
    check("队列项共享已编码 JSON 串（encoded=True）", ok_items)

    # ---- ③ sse_event(encoded=True) 不重复编码，直接出同一文本 ----
    calls2 = []

    def counting2(*a, **kw):
        calls2.append(1)
        return real_dumps(*a, **kw)

    httpd.json.dumps = counting2
    try:
        frame = httpd.sse_event("vfd", expected, encoded=True)
    finally:
        httpd.json.dumps = real_dumps
    check("sse_event(encoded=True) 不再调用 json.dumps", not calls2)
    check("SSE 帧 data 行含预编码 JSON",
          ("data: %s" % expected) in frame)

    # ---- ④ 未编码路径（prime snapshot）照常现编码 ----
    calls3 = []

    def counting3(*a, **kw):
        calls3.append(1)
        return real_dumps(*a, **kw)

    httpd.json.dumps = counting3
    try:
        frame2 = httpd.sse_event("snapshot", {"a": 1})
    finally:
        httpd.json.dumps = real_dumps
    check("未编码路径仍调用 json.dumps 一次", len(calls3) == 1)
    check("未编码路径产物正确", 'data: {"a":1}' in frame2)

    print("\nSSE 编码共享锁：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
