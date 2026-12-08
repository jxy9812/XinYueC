#include"XMemoryTest.h"
#include"XTestMenu.h"
#include"XMemory.h"
#include"XPrintf.h"
#include"XAction.h"

/* [2026-12-08 FIX-REALLOC] 回归锁（挂在既有 XMemory 测试族，未新建文件）：
 * XMemory_realloc_isMalloc 对「已有块的重分配」必须 fail-closed 返回 NULL
 * 且不崩——isMalloc 族拿不到旧块尺寸，按新尺寸 memcpy 会越过旧块末尾读；
 * 失败返回后原块必须仍然有效（内容不变、可写、可释放）。仅保留两条安全
 * 分支：realloc(NULL,n) 等价 malloc；realloc(p,0) 等价 free+NULL。
 * 运行入口：测试代码 → XMemory → 「realloc isMalloc fail-closed 回归」，
 * 或 bin/XGuiTestMenuSweep --only fail-closed。 */
static void XMemoryTest_reallocIsMallocFailsClosed(void)
{
	int failed = 0;
	unsigned char* p;
	unsigned char* q;
	void* m;
	int i;
	XPrintf("========== XMemory_realloc_isMalloc fail-closed 回归 ==========\n");

	/* ① 已有块扩容：返回 NULL，原块内容保持不变且仍可写（未被释放） */
	p = (unsigned char*)XMalloc_System(16);
	if (!p)
	{
		XPrintf("[FAIL] XMalloc_System(16) 失败，用例无法执行\n");
		return;
	}
	XMemset(p, 0xAB, 16);
	q = (unsigned char*)XMemory_realloc_isMalloc(p, 4096, XMEMORY_TYPE_SYSTEM);
	if (q != NULL)
	{
		XPrintf("[FAIL] 已有块扩容应返回 NULL，实际 %p\n", (void*)q);
		++failed;
		XFree_System(q);
	}
	for (i = 0; i < 16; ++i)
	{
		if (p[i] != 0xAB)
		{
			XPrintf("[FAIL] 原块内容在失败返回后被破坏 @%d\n", i);
			++failed;
			break;
		}
	}
	p[0] = 0xCD; /* 原块仍可写 = 未被释放 */
	XFree_System(p);

	/* ② realloc(NULL, n) 仍等价 malloc（安全分支保留） */
	m = XMemory_realloc_isMalloc(NULL, 16, XMEMORY_TYPE_SYSTEM);
	if (m == NULL)
	{
		XPrintf("[FAIL] realloc(NULL,16) 应等价 malloc，实际 NULL\n");
		++failed;
	}
	else
	{
		XFree_System(m);
	}

	/* ③ realloc(p, 0) 仍等价 free + NULL（安全分支保留） */
	m = XMalloc_System(8);
	if (m != NULL)
	{
		void* r = XMemory_realloc_isMalloc(m, 0, XMEMORY_TYPE_SYSTEM);
		if (r != NULL)
		{
			XPrintf("[FAIL] realloc(p,0) 应返回 NULL，实际 %p\n", r);
			++failed;
			XFree_System(r);
		}
		/* m 已按语义释放，此后不得再访问 */
	}

	if (failed == 0)
		XPrintf("[PASS] XMemory_realloc_isMalloc fail-closed 回归：4 项断言全过\n");
	else
		XPrintf("[FAIL] XMemory_realloc_isMalloc fail-closed 回归：%d 项失败\n", failed);
}
static void XMemoryTest_reallocIsMallocFailsClosed_wrapper(XVariant* data)
{
	(void)data;
	XMemoryTest_reallocIsMallocFailsClosed();
}

void XTestMenu_XMemoryTest(XTestMenu* root)
{
	XTestMenu* menu = XTestMenu_create("XMemory");
	XTestMenu_addMenu(root, menu);
	{
		XAction* action = XTestMenu_addAction(menu, "realloc isMalloc fail-closed 回归");
		XTestMenu_setActionFunction(action, XMemoryTest_reallocIsMallocFailsClosed_wrapper);
	}
	XTestMenu_XMultiPoolTest(menu);
	XTestMenu_XVariablePoolTest(menu);
}
