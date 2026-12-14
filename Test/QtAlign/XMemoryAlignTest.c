/**
 * @file       XMemoryAlignTest.c
 * @brief      XMemory_realloc_isMalloc fail-closed 契约 + 桌面系统槽
 *             realloc 对齐测试。
 * @details    锁定 Src/XCore/XMemory/XMemory.c 的两条重分配路径：
 *             - `XMemory_realloc_isMalloc`（XMemory.c:725，isMalloc 族拿不到
 *               旧块尺寸，[2026-12-08 FIX-REALLOC] 起「已有块 + 新尺寸>0」
 *               一律 fail-closed 返回 NULL——旧实现按新尺寸 memcpy 会越过
 *               旧块末尾读（未定义行为））；ptr==NULL 等价 malloc、size==0
 *               等价 free（与 libc realloc 同口径的两条安全分支）；
 *             - 桌面 `XMemory_realloc` 系统槽（xmemory_system_realloc，
 *               XMemory.c:210，带 16 字节请求尺寸头的 libc realloc）：扩容/
 *               缩容后公共区内容保持，正常 realloc 语义不受 fail-closed 影响。
 *             Qt 依据：Qt 容器扩容从不「按新尺寸 memcpy 旧块」——
 *             QByteArray::reallocData / QArrayData::reallocateUnaligned
 *             （qtbase src/corelib/tools/qarraydata.cpp）由分配器 realloc
 *             保留旧块并以 QArrayData 头的 alloc（旧容量）回查尺寸；
 *             isMalloc 族没有这条信息，故「已有块重分配」在 Qt 侧亦无对应
 *             用法，fail-closed 与 Qt 语义一致。
 * @note       C99；用例内分配全部回收，运行器泄漏门（零容忍）复核。
 *             用例 ③「确实释放了」由泄漏门锁定：实现若只返回 NULL 不释放，
 *             本用例结束时堆计数必增，泄漏门必红。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XMemory.h"
#include <stddef.h>

/* ---- ① 已有块 + size>0：fail-closed 返回 NULL，原块保持有效 ----
 * 扩容/缩容两个方向都断言（旧 bug 在扩容方向越界读；本函数无从得知
 * size 与旧尺寸的大小关系，故两方向一律 NULL）。原块未释放的证据：
 * 重新写入的模式内容原样可读 + 结尾还能安全 XFree（若实现错误地释放了
 * 原块，这里的 XFree 即双重释放，被堆/泄漏门抓到）。 */
XQ_TEST(XMemory, reallocIsMallocExistingBlockFailClosed)
{
    unsigned char* p;
    void* r;
    size_t i;
    const size_t kOld = 32;

    p = (unsigned char*)XMalloc(kOld, XMEMORY_TYPE_SYSTEM);
    XQ_REQUIRE(p != NULL);
    for (i = 0; i < kOld; ++i)
        p[i] = (unsigned char)(i ^ 0x5A);

    /* 扩容方向：新尺寸 > 旧尺寸（旧实现在此越界读） */
    r = XMemory_realloc_isMalloc(p, kOld * 4, XMEMORY_TYPE_SYSTEM);
    XQ_CHECK_MSG(r == NULL, "已有块扩容必须 fail-closed 返回 NULL");
    for (i = 0; i < kOld; ++i)
        XQ_CHECK_MSG(p[i] == (unsigned char)(i ^ 0x5A),
                     "fail-closed 后原块内容必须原样保持");
    XQ_CHECK_MSG(p != NULL, "调用方仍持有原指针");

    /* 缩容方向：新尺寸 < 旧尺寸，同样 fail-closed */
    r = XMemory_realloc_isMalloc(p, kOld / 2, XMEMORY_TYPE_SYSTEM);
    XQ_CHECK_MSG(r == NULL, "已有块缩容同样必须 fail-closed 返回 NULL");
    for (i = 0; i < kOld; ++i)
        XQ_CHECK(p[i] == (unsigned char)(i ^ 0x5A));

    XFree(p, XMEMORY_TYPE_SYSTEM);
}

/* ---- ② ptr==NULL：等价 malloc（返回非 NULL，可写满 size 字节） ---- */
XQ_TEST(XMemory, reallocIsMallocNullPtrIsMalloc)
{
    unsigned char* p;
    size_t i;
    const size_t kSize = 128;

    p = (unsigned char*)XMemory_realloc_isMalloc(NULL, kSize,
                                                 XMEMORY_TYPE_SYSTEM);
    XQ_REQUIRE(p != NULL);
    for (i = 0; i < kSize; ++i)
        p[i] = (unsigned char)(i + 1);
    for (i = 0; i < kSize; ++i)
        XQ_CHECK(p[i] == (unsigned char)(i + 1));

    XFree(p, XMEMORY_TYPE_SYSTEM);
}

/* ---- ③ ptr!=NULL + size==0：等价 free（返回 NULL，原块已释放） ----
 * 返回后 p 即悬垂，不得再读写；「确实释放了」由运行器泄漏门（零容忍）
 * 锁定——实现若漏掉 XFree，堆计数在用例结束时必增、泄漏门必红。 */
XQ_TEST(XMemory, reallocIsMallocZeroSizeIsFree)
{
    unsigned char* p;
    void* r;

    p = (unsigned char*)XMalloc(64, XMEMORY_TYPE_SYSTEM);
    XQ_REQUIRE(p != NULL);
    p[0] = 0xAB;

    r = XMemory_realloc_isMalloc(p, 0, XMEMORY_TYPE_SYSTEM);
    XQ_CHECK_MSG(r == NULL, "size==0 等价 free，返回 NULL");
}

/* ---- ④ 桌面系统槽 XMemory_realloc 不受 fail-closed 影响 ----
 * xmemory_system_realloc（XMemory.c:210）= 带 16 字节请求尺寸头的
 * libc realloc：扩容/缩容后公共区（min(旧,新) 字节）内容保持。 */
XQ_TEST(XMemory, systemReallocPreservesContent)
{
    unsigned char* p;
    size_t i;
    const size_t kSmall = 32;
    const size_t kBig = 128;
    const size_t kShrunk = kSmall + 8;

    p = (unsigned char*)XMalloc_System(kSmall);
    XQ_REQUIRE(p != NULL);
    for (i = 0; i < kSmall; ++i)
        p[i] = (unsigned char)(i ^ 0xA5);

    /* 扩容：前 kSmall 字节内容保持 */
    p = (unsigned char*)XMemory_realloc(p, kBig, XMEMORY_TYPE_SYSTEM);
    XQ_REQUIRE(p != NULL);
    for (i = 0; i < kSmall; ++i)
        XQ_CHECK(p[i] == (unsigned char)(i ^ 0xA5));
    for (i = kSmall; i < kBig; ++i)
        p[i] = (unsigned char)(i);

    /* 缩容：公共区（kShrunk 字节）内容保持——前 kSmall 字节仍是首轮
     * 模式（i^0xA5），kSmall..kShrunk-1 是扩容后写入的 i */
    p = (unsigned char*)XMemory_realloc(p, kShrunk, XMEMORY_TYPE_SYSTEM);
    XQ_REQUIRE(p != NULL);
    for (i = 0; i < kSmall; ++i)
        XQ_CHECK(p[i] == (unsigned char)(i ^ 0xA5));
    for (i = kSmall; i < kShrunk; ++i)
        XQ_CHECK(p[i] == (unsigned char)(i));

    XFree_System(p);
}

/* ---- ⑤ 对齐分配契约：XAlignedMalloc_System ↔ XAlignedFree_System ----
 * [2026-12-13] FatFS diskio 两平台曾把对齐块用 XFree_System 释放（对齐块
 * 前 8B 是原始分配指针，按普通系统块头解析 ⇒ free 错地址 / invalid free）。
 * 本用例锁框架对齐分配 API 的契约：返回指针满足请求对齐、内容可读写、
 * 由 XAlignedFree_System 正常回收（漏释放由用例级泄漏门兜底）。 */
XQ_TEST(XMemory, alignedMallocFreePairing)
{
    static const size_t kAligns[] = { 16, 64, 512 };
    const size_t kSize = 2048;
    size_t ai;
    size_t i;

    for (ai = 0; ai < sizeof(kAligns) / sizeof(kAligns[0]); ++ai) {
        size_t align = kAligns[ai];
        unsigned char* p =
            (unsigned char*)XAlignedMalloc_System(kSize, align);
        XQ_REQUIRE(p != NULL);
        XQ_CHECK_MSG(((size_t)p % align) == 0,
                     "返回指针必须按 %zu 字节对齐（实际地址 %p）",
                     align, (void*)p);
        for (i = 0; i < kSize; ++i)
            p[i] = (unsigned char)(i ^ (unsigned char)align);
        for (i = 0; i < kSize; ++i)
            XQ_CHECK(p[i] == (unsigned char)(i ^ (unsigned char)align));
        XAlignedFree_System(p);
    }
}

/* ---- ⑥ 平台堆治理入口：XMemory_systemTrim 可调用且不影响后续分配 ----
 * [2026-12-13] XGuiServer 会话关闭原直接 extern malloc_trim（glibc 专有、
 * MSVC 无声明）。现收口到 XMemory_systemTrim：glibc 下调 malloc_trim(0)，
 * 其他平台空操作。本用例锁定 API 存在、可重复调用，且 trim 后系统堆仍能
 * 正常分配/读写/释放（trim 只归还空闲页，不得破坏在用块）。 */
XQ_TEST(XMemory, systemTrimSmoke)
{
    unsigned char* p;
    int i;

    for (i = 0; i < 3; ++i)
        XMemory_systemTrim();
    p = (unsigned char*)XMalloc_System(256);
    XQ_REQUIRE(p != NULL);
    p[0] = 0x5A;
    p[255] = 0xA5;
    XQ_CHECK(p[0] == 0x5A);
    XQ_CHECK(p[255] == 0xA5);
    XFree_System(p);
    XMemory_systemTrim();
}
