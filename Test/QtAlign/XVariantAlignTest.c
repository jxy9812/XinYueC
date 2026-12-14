/**
 * @file       XVariantAlignTest.c
 * @brief      XVariant 栈对象守卫回归契约测试（init 类型白名单判据）。
 * @details    缺陷（B3 批，与 XTextFormat 的 xtf_typeKnown 同型）：
 *             `XVariant_init`（XVariant.c，改前 :79-120）的栈防呆只判
 *             `m_class.m_vtable == XVariant_class_init()`；栈上同址复用上一轮
 *             对象、或别的结构体首字段恰好残留同一个虚表指针时，m_type /
 *             m_data / m_dataSize 仍是垃圾 ⇒ 垃圾被当成「已初始化对象」并按
 *             `m_data != NULL && m_dataSize > 0` 直接 `XFree_System`。
 *
 *             现行判据（XVariant.c 的 xvariant_isInited，三条**同时**成立）：
 *             ① 虚表精确等于 XVariant 虚表；
 *             ② m_type 在类型白名单 0..XVariantType_User(=37) 内
 *                （枚举取证：XVariantTypeOps.h:16-55；User 无操作表 ⇒
 *                裸字节 memcpy/XFree_System，仍可用）；
 *             ③ (m_data == NULL || m_dataSize > 0)——「有大小无指针」不是
 *                正常形态（init 分配失败把 dataSize 归零；deinit 留下
 *                m_data==NULL/dataSize>0，两者都满足本式）。
 *             任一条不成立 ⇒ 整块 memset 后按全新对象初始化，**不释放任何
 *             指针**；三条都成立 ⇒ 先释放旧载荷再初始化（防泄漏契约不变）。
 *             copy/move 的「目标未初始化」判定与 init 同源（同一 helper）。
 *
 *             覆盖（对应任务书 ①~⑦）：
 *             ① `initOnA5StackJunk`：整块 0xA5 的未初始化栈对象上 init 不崩、
 *                0xA5 残值指针不被 free（堆计数只增不减 + 值正确）；
 *             ② `initOnForgedVtablePoison`：伪造「虚表真 + m_type=0xA5 +
 *                垃圾 m_dataSize + 堆哨兵」的毒对象，init 必须按全新对象
 *                处理（哨兵不被 free）；同用例 (b) 锁条件③（copy 路径上
 *                「虚表真 + 已知类型 + m_data≠NULL 且 m_dataSize==0」）；
 *             ③ `initSetDeinitRoundtrip`：正常 init→set（同型/换型）→copy→
 *                deinit 往返，账目归零；
 *             ④ `reinitFreesOldPayloadOnce`：已初始化对象重复 init 只释放
 *                旧载荷一次（同尺寸再分配 ⇒ 堆计数净增 0，不 free 两次）；
 *             ⑤ `userTypeBoundary`：User=37 合法可用（init/copy/deinit 往返），
 *                38 不再是白名单成员（伪造对象走全新对象分支，哨兵不被 free），
 *                并锁 `XVariantTypeOps_forType` 的 [Pair, User) 区间；
 *             ⑥ `deinitMalformedShapeNoFree`：deinit 对「m_dataSize>0 且
 *                m_data==NULL」的畸形态不 free、不把 NULL 喂给 ops->deinit；
 *             ⑦ `setDataRefOnPoisonTargetNoFree`：**接管接口**
 *                `XVariant_setDataRef` 的毒目标守卫（2026-11-18 B4 批根修）
 *                ——旧实现只判 `if (var->m_data) XClassDeinit(var);` ⇒ 毒
 *                对象上的垃圾 m_data 会被**误 free**；改后与 init/copy/move
 *                同源的三条件判据（xvariant_isInited）生效：未初始化 ⇒
 *                整块清零后接管、**不释放任何指针**；
 *             ⑧ `setDataRefTakeoverRoundtrip`：正常接管语义往返（旧载荷被
 *                释放、外部块所有权移交变体、析构时归还堆账、自接管不释放）；
 *             ⑨ `setDataRefAfterSetValueNullNoLeak`：置 NULL 值后接管外部块
 *                ——旧载荷必须被释放，且不得留下「有指针无大小」畸形态
 *                （B4 批复核意见第三条：`XVariant_setValue_null` 改前只把
 *                dataSize 归零而保留 m_data，该畸形态会让 setDataRef 的
 *                守卫支路丢弃旧载荷 ⇒ 漏 24 字节）；
 *             ⑩ `setDataRefOnHeapPoisonKeepsShellOwnership`：堆 XVariant
 *                被毒成该畸形态后接管 ⇒ 垃圾指针不被 free，且**堆壳归属位
 *                不得丢失**（守卫支路须保全类头位，否则每次漏 56 字节壳）；
 *             ⑪ 泄漏门：每用例自收全部资源，运行器
 *                `--leak-tolerance=0` 零容忍。
 * @note       C99；堆计数口径与 xq_align_run.c 的 xq_mem_now 一致（系统堆 +
 *             多级池 + 可变池）。系统堆按 `malloc_usable_size` 记账 ⇒ 断言
 *             只用「增/减方向」与「同尺寸再分配的净增 0」，不写死字节数。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XVariant.h"
#include "XVariantTypeOps.h"
#include "XClass.h"
#include "XMemory.h"

#include <string.h>

/** @brief 当前框架分配器在用字节（系统堆 + 多级池 + 可变池，同 xq_mem_now）。 */
static size_t xv_memNow(void)
{
    XMemoryStatistics sys = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
    XMemoryStatistics mp = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    XMemoryStatistics vp = XMemory_statistics_2(XMEMORY_TYPE_VARIABLEPOOL);
    return sys.systemBytes + mp.poolUsedBytes + vp.poolUsedBytes;
}

/** @brief 造一个「虚表真 + 指定 m_type/m_data/m_dataSize」的伪造对象。
 * @details 只用于构造测试输入：先把 m_class 置成本类初始化态（内存方法/堆
 *          位就位），再把数据三元组写成想要的（可能是垃圾的）值。 */
static void xv_forge(XVariant* v, int type, void* data, size_t dataSize)
{
    XMemset(v, 0, sizeof(*v));
    XClass_init((XClass*)v);
    XClassGetVtable(v) = XVariant_class_init();
    v->m_type = type;
    v->m_data = data;
    v->m_dataSize = dataSize;
}

/* ==================== ① 整块 0xA5 的未初始化栈对象 ==================== */

/**
 * @brief 未清零栈对象上 init 不崩、0xA5 残值指针不被 free。
 * @details 0xA5 填充下虚表/`m_data` 全是栈垃圾（`m_data` = 0xA5A5… 非 NULL），
 *          改前若按「虚表相等」误判会 free 该残值（glibc 直接 abort）；守卫
 *          必须整块清零后按全新对象初始化。判据：
 *          ① init 后三元组/值正确（不是把垃圾当数据）；
 *          ② 堆计数只多了新载荷（没有释放残值块的迹象）；
 *          ③ 载荷 deinit 后可完全收回。
 */
XQ_TEST(XVariant, initOnA5StackJunk)
{
    XVariant junk;
    int32_t value = 4242;
    size_t before;
    size_t after;
    long long delta;

    XVariant_class_init(); /* 预热懒建虚表，一次性增长不计入本用例账目 */
    XMemset(&junk, 0xA5, sizeof(junk));
    /* 前置：这确实是一个「未初始化 + 残值虚表/残值指针」的对象 */
    XQ_CHECK(XClassGetVtable(&junk) != XVariant_class_init());
    XQ_CHECK(junk.m_data != NULL);

    before = xv_memNow();
    XVariant_init(&junk, &value, sizeof(value), XVariantType_Int32);
    after = xv_memNow();
    delta = (long long)after - (long long)before;

    XQ_CHECK(delta > 0); /* 只分配了新载荷；若释放了残值块 delta 会是负的 */
    XQ_EQ_I64(junk.m_type, XVariantType_Int32);
    XQ_EQ_SIZE(junk.m_dataSize, sizeof(value));
    XQ_CHECK_PTR(junk.m_data);
    XQ_EQ_I64(XVariant_toInt32(&junk), value);
    XQ_CHECK(XVariant_isValid(&junk));

    XClassDeinit(&junk);
    XQ_CHECK(junk.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), before);
}

/* ==================== ② 伪造「虚表真 + 垃圾三元组」毒对象 ==================== */

/**
 * @brief 虚表指针残留真值、m_type/m_dataSize 是垃圾时，init/copy 必须按
 *        全新对象处理，不得 free 垃圾指针。
 * @details (a) init 路径：`m_type = 0xA5`（负数 int 残值同款）、
 *          `m_dataSize = 64` 垃圾、`m_data` = 堆哨兵。改前「虚表相等」
 *          即判已初始化 ⇒ free 哨兵（堆计数掉头向下）；改后白名单判 0xA5
 *          非法 ⇒ 整块清零，哨兵仍归用例，计数只增不减。
 *          (b) copy 路径：`m_type = Int32`（白名单内）+ `m_data` = 堆哨兵 +
 *          `m_dataSize = 0`（有指针无大小）⇒ 条件③不成立 ⇒ 必须走全新
 *          对象分支；改前 copy 只判「目标虚表为 NULL」，会把哨兵交给
 *          XClassDeinit 释放（账目掉头向下）。
 */
XQ_TEST(XVariant, initOnForgedVtablePoison)
{
    XVariant poison;
    XVariant src;
    int32_t seed = 55;
    int32_t value = 99;
    void* sentinel = NULL;
    size_t pre;
    size_t base;
    long long delta;

    XVariant_class_init();

    /* (a) init：虚表真 + m_type 垃圾 + 垃圾 dataSize + 堆哨兵 */
    pre = xv_memNow();
    sentinel = XMalloc_System(64);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x5A, 64);
    xv_forge(&poison, 0xA5, sentinel, 64);
    base = xv_memNow();
    XVariant_init(&poison, &value, sizeof(value), XVariantType_Int32);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta > 0, "毒对象 init 释放了垃圾指针（delta=%lld）", delta);
    XQ_EQ_I64(poison.m_type, XVariantType_Int32);
    XQ_EQ_SIZE(poison.m_dataSize, sizeof(value));
    XQ_EQ_I64(XVariant_toInt32(&poison), value);
    if (delta > 0)
        XFree_System(sentinel); /* 守卫按全新对象处理 ⇒ 哨兵仍归用例回收 */
    XClassDeinit(&poison);
    XQ_EQ_SIZE(xv_memNow(), pre);

    /* (b) copy：虚表真 + 白名单内类型 + m_data≠NULL 且 m_dataSize==0 */
    pre = xv_memNow();
    sentinel = XMalloc_System(48);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x3C, 48);
    XMemset(&src, 0, sizeof(src));
    XVariant_init(&src, &seed, sizeof(seed), XVariantType_Int32);
    xv_forge(&poison, XVariantType_Int32, sentinel, 0);
    base = xv_memNow();
    XVariant_setValue(&poison, &src); /* → XClassCopy → VXVariant_copy */
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta > 0, "毒对象 copy 释放了垃圾指针（delta=%lld）", delta);
    XQ_EQ_I64(poison.m_type, XVariantType_Int32);
    XQ_EQ_SIZE(poison.m_dataSize, sizeof(seed));
    XQ_EQ_I64(XVariant_toInt32(&poison), seed);
    if (delta > 0)
        XFree_System(sentinel);
    XClassDeinit(&poison);
    XClassDeinit(&src);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ③ 正常 init→set→deinit 往返 ==================== */

/**
 * @brief 正常对象的值语义往返：init / 同型 set / 换型 set / Variant 间拷贝 /
 *        deinit，账目归零。
 */
XQ_TEST(XVariant, initSetDeinitRoundtrip)
{
    XVariant v;
    XVariant src;
    int32_t seed = 11;
    double dbl = 2.5;
    size_t pre;

    XVariant_class_init();
    pre = xv_memNow();

    XMemset(&v, 0, sizeof(v));
    XVariant_init(&v, &seed, sizeof(seed), XVariantType_Int32);
    XQ_EQ_I64(XVariant_toInt32(&v), seed);

    /* 同型重设：不换块，只覆盖载荷 */
    XVariant_setValue_int(&v, 77);
    XQ_EQ_I64(XVariant_toInt32(&v), 77);
    XQ_EQ_SIZE(v.m_dataSize, sizeof(int32_t));

    /* 换型：先析构旧载荷，再按新类型分配 */
    XVariant_setValue_double(&v, dbl);
    XQ_EQ_I64(XVariant_type(&v), XVariantType_Double);
    XQ_EQ_SIZE(v.m_dataSize, sizeof(double));
    XQ_CHECK(XVariant_toDouble(&v) == dbl);
    XQ_CHECK(XVariant_isValid(&v));

    /* Variant 间拷贝（深拷贝）：Double → Int32 换型分支 */
    XMemset(&src, 0, sizeof(src));
    XVariant_init(&src, &seed, sizeof(seed), XVariantType_Int32);
    XVariant_setValue(&v, &src);
    XQ_EQ_I64(XVariant_type(&v), XVariantType_Int32);
    XQ_EQ_I64(XVariant_toInt32(&v), seed);
    XQ_CHECK(v.m_data != src.m_data); /* 深拷贝：各自持有载荷 */

    XClassDeinit(&src);
    XClassDeinit(&v);
    XQ_CHECK(v.m_data == NULL);
    XQ_CHECK(src.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ④ 重复 init 只释放旧载荷一次 ==================== */

/**
 * @brief 已初始化对象重复 init：旧载荷恰好释放一次（防泄漏契约不变）。
 * @details 同尺寸再分配 ⇒ 释放的可用块与新分配的可用块同值 ⇒ 堆计数必须
 *          净增 0。若「没释放」会 +1 块，若「释放两次」glibc 直接 abort。
 */
XQ_TEST(XVariant, reinitFreesOldPayloadOnce)
{
    XVariant v;
    int32_t a = 1;
    int32_t b = 2;
    size_t pre;
    size_t afterFirst;
    size_t afterSecond;

    XVariant_class_init();
    pre = xv_memNow();

    XMemset(&v, 0, sizeof(v));
    XVariant_init(&v, &a, sizeof(a), XVariantType_Int32);
    afterFirst = xv_memNow();
    XQ_CHECK(afterFirst > pre);

    /* 同一对象、同尺寸重复 init：判据三条都成立 ⇒ 释放旧块后再分配 */
    XVariant_init(&v, &b, sizeof(b), XVariantType_Int32);
    afterSecond = xv_memNow();
    XQ_EQ_SIZE(afterSecond, afterFirst); /* 净增 0：只释放了一次 */
    XQ_EQ_I64(XVariant_toInt32(&v), b);

    XClassDeinit(&v);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ⑤ User 类型与 37/38 边界 ==================== */

/**
 * @brief User(=37) 合法可用；38 不再是白名单成员。
 * @details 37 在枚举内且无 XVariantTypeOps 表（XVariantTypeOps.c:48-53 的
 *          [ExtensionFirst, User) 区间）⇒ 裸字节 memcpy/XFree_System。
 *          边界用同一份伪造对象对拍：`m_type=37` 被视为已初始化 ⇒ init 会
 *          释放旧哨兵（计数掉头向下）；`m_type=38` 被视为未知 ⇒ 整块清零、
 *          哨兵不被释放（计数只增不减）。
 */
XQ_TEST(XVariant, userTypeBoundary)
{
    XVariant v;
    XVariant copy;
    int32_t payload = 0x1234;
    void* sentinel = NULL;
    size_t pre;
    size_t base;
    long long delta;

    XVariant_class_init();
    pre = xv_memNow();

    /* 37 = XVariantType_User：init → 裸字节载荷 → copy → deinit 往返 */
    XMemset(&v, 0, sizeof(v));
    XVariant_init(&v, &payload, sizeof(payload), XVariantType_User);
    XQ_EQ_I64(XVariantType_User, 37);
    XQ_EQ_I64(XVariant_type(&v), XVariantType_User);
    XQ_EQ_SIZE(XVariant_dataSize(&v), sizeof(payload));
    XQ_CHECK_PTR(XVariant_data(&v));
    XQ_CHECK(XMemcmp(XVariant_data(&v), &payload, sizeof(payload)) == 0);
    XQ_CHECK(XVariant_isValid(&v)); /* 只判「类型 != NULL」：User 是有效类型 */

    XMemset(&copy, 0, sizeof(copy));
    XVariant_init(&copy, NULL, 0, XVariantType_NULL);
    XClassCopy(&copy, &v);
    XQ_EQ_I64(XVariant_type(&copy), XVariantType_User);
    XQ_EQ_SIZE(XVariant_dataSize(&copy), sizeof(payload));
    XQ_CHECK(copy.m_data != v.m_data);
    XQ_CHECK(XMemcmp(XVariant_data(&copy), &payload, sizeof(payload)) == 0);
    XClassDeinit(&copy);
    XClassDeinit(&v);

    /* 操作表区间：[Pair, User) 有表；User 本身与 38 都没有（裸字节回落） */
    XQ_CHECK(XVariantTypeOps_forType(XVariantType_Pair) != NULL);
    XQ_CHECK(XVariantTypeOps_forType(XVariantType_User - 1) != NULL);
    XQ_CHECK(XVariantTypeOps_forType(XVariantType_User) == NULL);
    XQ_CHECK(XVariantTypeOps_forType(XVariantType_User + 1) == NULL);

    /* 边界对拍 A：m_type = 37（白名单内 + 虚表真 + 有大小）⇒ 视为已初始化 */
    sentinel = XMalloc_System(32);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x11, 32);
    xv_forge(&v, XVariantType_User, sentinel, 32);
    base = xv_memNow();
    XVariant_init(&v, &payload, sizeof(payload), XVariantType_Int32);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta < 0, "User=37 未被当作已初始化类型（delta=%lld）", delta);
    XQ_EQ_I64(XVariant_toInt32(&v), payload);
    XClassDeinit(&v); /* 哨兵已由 init 释放；这里只收新载荷 */
    XQ_EQ_SIZE(xv_memNow(), pre);

    /* 边界对拍 B：m_type = 38（白名单外）⇒ 视为未知，哨兵不被释放 */
    sentinel = XMalloc_System(32);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x22, 32);
    xv_forge(&v, XVariantType_User + 1, sentinel, 32);
    base = xv_memNow();
    XVariant_init(&v, &payload, sizeof(payload), XVariantType_Int32);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta > 0, "38 被判成了白名单内类型（delta=%lld）", delta);
    XQ_EQ_I64(XVariant_toInt32(&v), payload);
    if (delta > 0)
        XFree_System(sentinel);
    XClassDeinit(&v);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ⑥ deinit 畸形态不 free ==================== */

/**
 * @brief 「m_dataSize>0 且 m_data==NULL」的畸形态：deinit 不 free、不把 NULL
 *        载荷喂给类型操作表的 deinit。
 * @details 该形态来自 init 分配失败或已 deinit 的对象（正常路径也会出现），
 *          deinit 必须在查操作表之前返回。判据：堆计数不变 + 三元组保持原样
 *          （deinit 只释放载荷，不改写 m_type/m_dataSize）。
 */
XQ_TEST(XVariant, deinitMalformedShapeNoFree)
{
    XVariant v;
    size_t before;

    XVariant_class_init();
    /* 用带操作表的重类型（String）覆盖「ops->deinit(NULL) 也不该被调用」 */
    xv_forge(&v, XVariantType_String, NULL, 64);
    before = xv_memNow();
    XClassDeinit(&v);
    XQ_EQ_SIZE(xv_memNow(), before);
    XQ_CHECK(v.m_data == NULL);
    XQ_EQ_SIZE(v.m_dataSize, 64);
    XQ_EQ_I64(v.m_type, XVariantType_String);
}

/* ==================== ⑦ 接管接口的毒目标守卫 ==================== */

/**
 * @brief `XVariant_setDataRef` 在毒目标上不得误 free 垃圾指针。
 * @details 缺陷（2026-11-18 B4 批根修前）：`XVariant_setDataRef`（改前
 *          XVariant.c:804-818）只判 `if (var->m_data) XClassDeinit(var);`
 *          ⇒ 毒对象（虚表真 + 垃圾 m_type + 垃圾 m_data）上 m_data 非 NULL
 *          就走 deinit ⇒ VXVariant_deinit 按垃圾 m_type 查类型操作表、
 *          最后 XFree_System(垃圾指针) ⇒ **误 free 野指针**。
 *          改后与 init/copy/move 同源：判据 xvariant_isInited 的三条
 *          （虚表精确等于 XVariant 虚表 + m_type 在白名单 0..User(=37) 内
 *          + (m_data==NULL || m_dataSize>0)）不成立 ⇒ 整块清零后直接接管
 *          外部数据，**不释放任何指针**。
 *          判据：(a) m_type=0xA5（白名单外）；(b) m_type=Int32（白名单内）
 *          但 m_data≠NULL 且 m_dataSize==0（条件③不成立）。
 *          两种毒形态下的堆哨兵都必须**仍归用例**（堆计数不因误 free 掉头
 *          向下），接管后 m_data/m_dataSize/m_type 指向新数据。
 */
XQ_TEST(XVariant, setDataRefOnPoisonTargetNoFree)
{
    XVariant poison;
    void* sentinel = NULL;
    void* payload = NULL;
    size_t pre;
    size_t base;
    long long delta;

    XVariant_class_init();
    pre = xv_memNow();

    /* (a) 虚表真 + m_type 垃圾（白名单外）+ 垃圾 dataSize */
    sentinel = XMalloc_System(64);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x5A, 64);
    payload = XMalloc_System(32);
    XQ_REQUIRE(payload != NULL);
    XMemset(payload, 0x33, 32);
    xv_forge(&poison, 0xA5, sentinel, 64);
    base = xv_memNow();
    XVariant_setDataRef(&poison, payload, 32, XVariantType_User);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta >= 0,
                 "毒目标(a) setDataRef 释放了垃圾指针（delta=%lld）", delta);
    XQ_CHECK(poison.m_data == payload);
    XQ_EQ_SIZE(poison.m_dataSize, 32);
    XQ_EQ_I64(poison.m_type, XVariantType_User);
    XQ_CHECK(XMemcmp(XVariant_data(&poison), payload, 32) == 0);
    /* 哨兵没被误 free ⇒ 仍归用例回收；被接管的 payload 归变体。 */
    XFree_System(sentinel);
    XClassDeinit(&poison);
    XQ_CHECK(poison.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), pre);

    /* (b) 虚表真 + 白名单内类型 + m_data≠NULL 但 m_dataSize==0 */
    sentinel = XMalloc_System(48);
    XQ_REQUIRE(sentinel != NULL);
    XMemset(sentinel, 0x3C, 48);
    payload = XMalloc_System(16);
    XQ_REQUIRE(payload != NULL);
    XMemset(payload, 0x21, 16);
    xv_forge(&poison, XVariantType_Int32, sentinel, 0);
    base = xv_memNow();
    XVariant_setDataRef(&poison, payload, 16, XVariantType_User);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK_MSG(delta >= 0,
                 "毒目标(b) setDataRef 释放了垃圾指针（delta=%lld）", delta);
    XQ_CHECK(poison.m_data == payload);
    XQ_EQ_SIZE(poison.m_dataSize, 16);
    XQ_EQ_I64(poison.m_type, XVariantType_User);
    XFree_System(sentinel);
    XClassDeinit(&poison);
    XQ_CHECK(poison.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ⑧ 正常接管语义往返 ==================== */

/**
 * @brief 正常对象的接管语义：旧载荷被释放、外部块所有权移交变体、析构归还
 *        堆账、自接管（同一指针）不释放也不重取。
 * @details 接口契约（XVariant.h）：`XVariant_setDataRef` 是**接管**语义
 *          ——成功后由 Variant 负责外部数据的生命周期（不复制、不再释放
 *          外部块）。判据：接管后 m_data 指向外部块且内容可读；变体析构
 *          后外部块被释放 ⇒ 堆计数回到基线；自接管路径只改大小与类型。
 */
XQ_TEST(XVariant, setDataRefTakeoverRoundtrip)
{
    XVariant v;
    int32_t seed = 7;
    void* payload = NULL;
    size_t pre;

    XVariant_class_init();
    pre = xv_memNow();

    XMemset(&v, 0, sizeof(v));
    XVariant_init(&v, &seed, sizeof(seed), XVariantType_Int32);
    XQ_EQ_I64(XVariant_toInt32(&v), seed);
    XQ_CHECK_PTR(v.m_data);

    /* 接管外部块：旧载荷（Int32）按旧类型释放，外部块所有权移交变体。 */
    payload = XMalloc_System(64);
    XQ_REQUIRE(payload != NULL);
    XMemset(payload, 0x77, 64);
    XVariant_setDataRef(&v, payload, 64, XVariantType_User);
    XQ_CHECK(v.m_data == payload);
    XQ_EQ_SIZE(v.m_dataSize, 64);
    XQ_EQ_I64(v.m_type, XVariantType_User);
    XQ_CHECK(XMemcmp(XVariant_data(&v), payload, 64) == 0);
    XQ_CHECK(XVariant_isValid(&v));

    /* 自接管（同一指针）：只更新大小与类型，不释放、不重取。 */
    XVariant_setDataRef(&v, payload, 32, XVariantType_User);
    XQ_CHECK(v.m_data == payload);
    XQ_EQ_SIZE(v.m_dataSize, 32);
    XQ_EQ_I64(v.m_type, XVariantType_User);

    /* 变体析构 ⇒ 释放被接管的外部块 ⇒ 堆账目回到基线。 */
    XClassDeinit(&v);
    XQ_CHECK(v.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ⑨ 「有指针无大小」形态不得被守卫漏掉旧载荷 ======== */

/**
 * @brief 置 NULL 值后接管外部块：旧载荷必须被释放，且不得留下
 *        「m_data≠NULL 且 m_dataSize==0」的畸形态。
 * @details 复核指出的一处语义收窄（2026-11-18 B4 批复核意见第三条）：
 *          `XVariant_setValue_null` → `setValue(var, NULL, 0, NULL)`
 *          （XVariant.c:508-511 → setValue :475-499）在「m_type 已是 NULL
 *          且 m_data≠NULL」时**不**走 XClassDeinit 分支，只把 m_dataSize
 *          归零 ⇒ 产出「有指针无大小」形态（m_data≠NULL && m_dataSize==0）。
 *          该形态下 xvariant_isInited 的条件③不成立 ⇒ `XVariant_setDataRef`
 *          走「未初始化」支路 ⇒ 旧载荷被整块清零**丢弃**（改前会
 *          XClassDeinit 释放它）⇒ 旧载荷泄漏 + 堆壳归属位一并丢失。
 *          修法（两处）：
 *          ① `setValue` 的 size==0 分支改为**释放旧载荷并归零** ⇒ 畸形态
 *             不再由库内产生；
 *          ② `XVariant_setDataRef` 的「未初始化」支路**保留类头位**
 *             （m_is_heap / m_memory，比照 XImage.c:802-816 的保全写法）⇒
 *             即便走到该支路，堆壳归属也不丢。
 *          判据：① 置 NULL 后是干净空态（m_data==NULL、m_dataSize==0）；
 *          ② 接管外部块后堆计数净减（旧载荷被释放 ⇒ 计数下降；若被守卫
 *             丢弃则计数持平）；③ 变体析构后堆账目回到基线。
 */
XQ_TEST(XVariant, setDataRefAfterSetValueNullNoLeak)
{
    XVariant v;
    int32_t payload = 0x5A5A;
    void* ext = NULL;
    size_t pre;
    size_t base;
    long long delta;

    XVariant_class_init();
    pre = xv_memNow();

    XMemset(&v, 0, sizeof(v));
    /* 类型为 NULL 但带载荷：init 允许（m_data≠NULL、m_dataSize>0）。 */
    XVariant_init(&v, &payload, sizeof(payload), XVariantType_NULL);
    XQ_CHECK_PTR(v.m_data);
    XQ_EQ_SIZE(v.m_dataSize, sizeof(payload));

    /* 置 NULL 值：不得留下「有指针无大小」的畸形态。 */
    XVariant_setValue_null(&v);
    XQ_CHECK_MSG(v.m_data == NULL,
                 "置 NULL 值后仍残留旧载荷指针（畸形态：有指针无大小）");
    XQ_EQ_SIZE(v.m_dataSize, 0);
    XQ_EQ_I64(v.m_type, XVariantType_NULL);

    /* 接管外部块：外部块在 base 之前分配 ⇒ 计数变化只反映旧载荷去留。 */
    ext = XMalloc_System(32);
    XQ_REQUIRE(ext != NULL);
    XMemset(ext, 0x33, 32);
    base = xv_memNow();
    XVariant_setDataRef(&v, ext, 32, XVariantType_User);
    delta = (long long)xv_memNow() - (long long)base;
    XQ_CHECK(v.m_data == ext);
    XQ_EQ_SIZE(v.m_dataSize, 32);
    XQ_EQ_I64(v.m_type, XVariantType_User);
    XQ_CHECK_MSG(delta <= 0,
                 "接管后堆计数未回落 %+lld 字节（旧载荷未被释放 ⇒ 泄漏）", delta);

    /* 变体析构 ⇒ 释放被接管的外部块 ⇒ 堆账目回到基线。 */
    XClassDeinit(&v);
    XQ_CHECK(v.m_data == NULL);
    XQ_EQ_SIZE(xv_memNow(), pre);
}

/* ==================== ⑩ 堆壳归属位在毒目标接管后不得丢失 ============== */

/**
 * @brief 堆 XVariant 被毒成「有指针无大小」形态后 setDataRef：垃圾指针
 *        不得被 free，堆壳归属位不得丢失（XClassDelete 必须释放壳）。
 * @details 复核意见第三条的另一半：「未初始化」支路的整块清零会把
 *          `XClass::m_is_heap`（堆壳归属位）与 `m_memory` 一并抹掉 ⇒
 *          调用方 XClassDelete 只析构、**不释放堆壳** ⇒ 每次泄漏一个
 *          XVariant 壳（sizeof(XVariant)=32，usable 40）。修法：支路里
 *          按「虚表身份」保留类头位（比照 Src/XGui/Graphics/XImage.c:802-816
 *          的保全写法）。
 *          判据：① 毒指针（0xDEADBEEF）不被 free（进程不崩、堆计数不
 *          掉头向下）；② 接管后 m_data 指向外部块；③ XClassDelete 之后
 *          堆账目回到基线（外部块 + 堆壳都被释放）。
 */
XQ_TEST(XVariant, setDataRefOnHeapPoisonKeepsShellOwnership)
{
    XVariant* hv = NULL;
    void* ext = NULL;
    size_t pre;

    XVariant_class_init();
    pre = xv_memNow();

    hv = XVariant_create(NULL, 0, XVariantType_NULL);
    XQ_REQUIRE(hv != NULL);
    XQ_CHECK(Class_IsHeap(hv));

    /* 毒化：判据③不成立（m_data≠NULL 但 m_dataSize==0）⇒ 走「未初始化」
       支路；指针是野值，绝不能被 free。 */
    hv->m_data = (void*)0xDEADBEEFu;
    hv->m_dataSize = 0;

    ext = XMalloc_System(48);
    XQ_REQUIRE(ext != NULL);
    XMemset(ext, 0x44, 48);
    XVariant_setDataRef(hv, ext, 48, XVariantType_User);
    XQ_CHECK(hv->m_data == ext);
    XQ_EQ_SIZE(hv->m_dataSize, 48);
    XQ_EQ_I64(hv->m_type, XVariantType_User);

    /* 堆壳归属位必须在接管后仍在 ⇒ XClassDelete 会连壳带外部块一起释放，
       堆账目回到基线。 */
    XClassDelete((XClass*)hv);
    XQ_EQ_SIZE(xv_memNow(), pre);
}
