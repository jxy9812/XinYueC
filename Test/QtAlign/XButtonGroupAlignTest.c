/**
 * @file       XButtonGroupAlignTest.c
 * @brief      XButtonGroup × Qt 6.8 QButtonGroup 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qbuttongroup.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/qbuttongroup.cpp
 *             （私有声明见同目录 qbuttongroup_p.h；detectCheckedButton 实现
 *             在本 .cpp:11-23）。
 *             关键语义：
 *             - 默认 exclusive=true（Q_PROPERTY 缺省）；
 *             - addButton 指定 id；仅 id == -1 自动分配负序 id，其余负值
 *               （含 -2）按显式 id 写入（qbuttongroup.cpp:213-221）：
 *               无映射 → -2；映射最小值 >= 0 → -2；映射最小值 < 0 → min-1；
 *               按钮换组时先从原组 removeButton；
 *             - setId 的 id==-1 是保留哨兵，写入被忽略
 *               （qbuttongroup.cpp:288-293）；setId **不校验成员**：非成员
 *               也写映射（id() 返回所设值、button(id) 返回该按钮；Qt 的
 *               mapping 是按按钮为键的整表），成员查询优先；
 *             - removeButton 若移的是 tracked 选中按钮，先
 *               detectCheckedButton（qbuttongroup.cpp:8-21、232-243）：
 *               互斥组直接落空，非互斥组回落到其他选中按钮；**非互斥组
 *               取消 tracked 选中成员**同样回落（qabstractbutton.cpp:
 *               593-599 的 `d->group->d_func()->detectCheckedButton()`）；
 *             - 成员先于组销毁（~QAbstractButton → removeButton）同走这条
 *               回落（qabstractbutton.cpp:446-453、qbuttongroup.cpp:232-243）；
 *             - addButton 只在**互斥组**处理「已选中成员」
 *               （qbuttongroup.cpp:223-224：`if (d->exclusive &&
 *               button->isChecked()) button->d_func()->notifyChecked();`）
 *               —— 非互斥组登记已选中按钮后 checkedButton()==NULL、
 *               checkedId()==-1，选中态原样保留；
 *             - 组析构把全体成员的 group 承载清空
 *               （qbuttongroup.cpp:99-103）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XABSTRACTBUTTON_ON && XBUTTONGROUP_ON

#include "XButtonGroup.h"
#include "XAbstractButton.h"
#include "XPushButton.h"
#include "XWidget.h"
#include "XObject.h"
#include "XVector.h"
#include "XClass.h"

/** @brief 组成员数（借用）。 */
static int64_t xbg_count(const XButtonGroup* group)
{
    const XVector* list = XButtonGroup_buttons(group);
    return list ? (int64_t)XVector_size_base((const XContainer*)list) : 0;
}

/** @brief 造一个可选中按钮（父为 NULL，用例自行释放）。 */
static XPushButton* xbg_makeButton(const char* text)
{
    XPushButton* button = XPushButton_create(NULL, 0);
    if (!button) return NULL;
    XAbstractButton_setText_2((XAbstractButton*)button, text);
    XAbstractButton_setCheckable((XAbstractButton*)button, true);
    return button;
}

/* ==================== ① 默认值 + id 映射 + 选中跟踪 ==================== */

XQ_TEST(XButtonGroup, defaultsIdsAndChecked)
{
    XButtonGroup* group = XButtonGroup_create(NULL);
    XPushButton* b1;
    XPushButton* b2;
    XPushButton* b3;

    XQ_REQUIRE(group != NULL);
    b1 = xbg_makeButton("一");
    b2 = xbg_makeButton("二");
    b3 = xbg_makeButton("三");
    XQ_REQUIRE(b1 != NULL && b2 != NULL && b3 != NULL);

    /* 构造默认：互斥、无成员、无选中、checkedId=-1。 */
    XQ_CHECK(XButtonGroup_exclusive(group));
    XQ_CHECK(XButtonGroup_exclusive(group));
    XQ_EQ_I64(xbg_count(group), 0);
    XQ_CHECK(XButtonGroup_checkedButton(group) == NULL);
    XQ_EQ_I64(XButtonGroup_checkedId(group), -1);
    XQ_CHECK(XButtonGroup_button(group, 0) == NULL);

    /* 指定 id 登记 + group() 回写（qbuttongroup.cpp:206-225）。 */
    XButtonGroup_addButton(group, (XAbstractButton*)b1, 10);
    XQ_EQ_I64(xbg_count(group), 1);
    XQ_CHECK(XButtonGroup_button(group, 10) == (XAbstractButton*)b1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b1), 10);
    XQ_CHECK(XAbstractButton_group((XAbstractButton*)b1) == (void*)group);
    /* 重复登记：对标 QButtonGroup::addButton（qbuttongroup.cpp:206-225）
     * `if (d->mapping.contains(button)) removeButton(button);` ——
     * 先摘除旧映射再按新参数追加，自动 id 重新分配（本机 Qt 6.8 探针：
     * addButton(p,5) 后 addButton(p) → id(p)==-2、button(5)==nullptr）。 */
    XButtonGroup_addButton(group, (XAbstractButton*)b1, -1);
    XQ_EQ_I64(xbg_count(group), 1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b1), -2);
    XQ_CHECK(XButtonGroup_button(group, 10) == NULL);
    XQ_CHECK(XButtonGroup_button(group, -2) == (XAbstractButton*)b1);
    /* 恢复为 10，便于后续 checkedId 断言。 */
    XButtonGroup_setId(group, (XAbstractButton*)b1, 10);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b1), 10);

    /* 自动 id 与 Qt 6.8.3 同式（qbuttongroup.cpp:213-221）：
     *   无映射 → -2；映射最小值 >= 0 → -2；映射最小值 < 0 → min-1。
     * 此时映射为 {b1:10}（全非负）⇒ 自动 id 是 **-2**（不是 9/非负数）。 */
    XButtonGroup_addButton(group, (XAbstractButton*)b2, -1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b2), -2);
    /* 映射 {10,-2} ⇒ min=-2 < 0 ⇒ next = -3。 */
    XButtonGroup_addButton(group, (XAbstractButton*)b3, -1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b3), -3);
    XQ_EQ_I64(xbg_count(group), 3);

    /* setId 往返；id==-1 是保留哨兵，写入被忽略。 */
    XButtonGroup_setId(group, (XAbstractButton*)b2, 20);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b2), 20);
    XButtonGroup_setId(group, (XAbstractButton*)b2, -1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)b2), 20);
    /* 非成员查询：-1。 */
    {
        XPushButton* outsider = xbg_makeButton("外");
        XQ_REQUIRE(outsider != NULL);
        XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), -1);
        XClassDelete((XClass*)outsider);
    }

    /* 选中跟踪：最近选中者成为 checkedButton，checkedId 跟随。 */
    XAbstractButton_setChecked((XAbstractButton*)b1, true);
    XQ_CHECK(XButtonGroup_checkedButton(group) == (XAbstractButton*)b1);
    XQ_EQ_I64(XButtonGroup_checkedId(group), 10);
    XAbstractButton_setChecked((XAbstractButton*)b2, true);
    XQ_CHECK(XButtonGroup_checkedButton(group) == (XAbstractButton*)b2);
    XQ_EQ_I64(XButtonGroup_checkedId(group), 20);
    /* 互斥组：b1 被取消。 */
    XQ_CHECK(!XAbstractButton_isChecked((XAbstractButton*)b1));

    /* 非互斥：允许同时选中；tracked 仍为最近选中者（Qt notifyChecked）。 */
    XButtonGroup_setExclusive(group, false);
    XAbstractButton_setChecked((XAbstractButton*)b1, true);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)b1) &&
             XAbstractButton_isChecked((XAbstractButton*)b2));
    XQ_CHECK(XButtonGroup_checkedButton(group) == (XAbstractButton*)b1);

    XButtonGroup_removeButton(group, (XAbstractButton*)b1);
    XButtonGroup_removeButton(group, (XAbstractButton*)b2);
    XButtonGroup_removeButton(group, (XAbstractButton*)b3);
    XQ_EQ_I64(xbg_count(group), 0);
    XClassDelete((XClass*)b1);
    XClassDelete((XClass*)b2);
    XClassDelete((XClass*)b3);
    XClassDelete((XClass*)group);
}

/* ==================== ② 摘除/析构的 tracked 与承载复位 ==================== */

XQ_TEST(XButtonGroup, removeAndDestroyBookkeeping)
{
    XButtonGroup* exclusive = XButtonGroup_create(NULL);
    XPushButton* e1;
    XPushButton* e2;

    XQ_REQUIRE(exclusive != NULL);
    e1 = xbg_makeButton("甲");
    e2 = xbg_makeButton("乙");
    XQ_REQUIRE(e1 != NULL && e2 != NULL);
    XButtonGroup_addButton(exclusive, (XAbstractButton*)e1, 1);
    XButtonGroup_addButton(exclusive, (XAbstractButton*)e2, 2);
    XAbstractButton_setChecked((XAbstractButton*)e1, true);
    XQ_CHECK(XButtonGroup_checkedButton(exclusive) == (XAbstractButton*)e1);

    /* 互斥组：移走 tracked 按钮 → detectCheckedButton 不回溯，落空。 */
    XButtonGroup_removeButton(exclusive, (XAbstractButton*)e1);
    XQ_CHECK(XButtonGroup_checkedButton(exclusive) == NULL);
    XQ_EQ_I64(XButtonGroup_checkedId(exclusive), -1);
    XQ_CHECK(XAbstractButton_group((XAbstractButton*)e1) == NULL);
    XQ_EQ_I64(xbg_count(exclusive), 1);

    /* 组析构：存活成员的 group 承载必须清空（qbuttongroup.cpp:99-103），
       否则按钮后续 setChecked 会解引用已释放的组。 */
    XClassDelete((XClass*)exclusive);
    XQ_CHECK(XAbstractButton_group((XAbstractButton*)e2) == NULL);
    /* 承载清空后按钮仍可独立选中（不再有互斥组语义）。 */
    XAbstractButton_setChecked((XAbstractButton*)e2, true);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)e2));

    /* 非互斥组：移走 tracked 按钮 → 回落到另一个仍选中的成员。 */
    {
        XButtonGroup* loose = XButtonGroup_create(NULL);
        XPushButton* l1;
        XPushButton* l2;
        XQ_REQUIRE(loose != NULL);
        l1 = xbg_makeButton("丙");
        l2 = xbg_makeButton("丁");
        XQ_REQUIRE(l1 != NULL && l2 != NULL);
        XButtonGroup_setExclusive(loose, false);
        XButtonGroup_addButton(loose, (XAbstractButton*)l1, 7);
        XButtonGroup_addButton(loose, (XAbstractButton*)l2, 8);
        XAbstractButton_setChecked((XAbstractButton*)l1, true);
        XAbstractButton_setChecked((XAbstractButton*)l2, true);
        XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)l2);
        XButtonGroup_removeButton(loose, (XAbstractButton*)l2);
        XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)l1);
        XQ_EQ_I64(XButtonGroup_checkedId(loose), 7);
        XClassDelete((XClass*)loose);
        XClassDelete((XClass*)l1);
        XClassDelete((XClass*)l2);
    }

    XClassDelete((XClass*)e1);
    XClassDelete((XClass*)e2);
}

/* ==================== ③ 非互斥组登记已选中成员不写 tracked ==================== */

XQ_TEST(XButtonGroup, nonExclusiveAddCheckedNotTracked)
{
    XButtonGroup* loose = XButtonGroup_create(NULL);
    XPushButton* n1;
    XPushButton* n2;

    XQ_REQUIRE(loose != NULL);
    n1 = xbg_makeButton("甲");
    n2 = xbg_makeButton("乙");
    XQ_REQUIRE(n1 != NULL && n2 != NULL);
    XButtonGroup_setExclusive(loose, false);

    /* 先选中、后登记（qbuttongroup.cpp:223-224 的 notifyChecked 被
       `d->exclusive &&` 门控，非互斥组不触发 → checkedButton 不写）。 */
    XAbstractButton_setChecked((XAbstractButton*)n1, true);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)n1));
    XButtonGroup_addButton(loose, (XAbstractButton*)n1, 1);
    /* 登记不改选中态本身。 */
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)n1));
    /* 旧行为（无条件写 m_checkedButton）下这两条为 n1/1 —— 回归锁。 */
    XQ_CHECK(XButtonGroup_checkedButton(loose) == NULL);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), -1);

    /* 登记后的 setChecked 才更新 tracked：notifyChecked 用 `if (group)`
       门（qabstractbutton.cpp:196-209，组外按钮哪个组都不碰），setChecked
       的触发点（qabstractbutton.cpp:614）不带 exclusive 门但也只通知
       **按钮自己的组**。故 n2 必须先登记——本用例初版漏了这行登记，
       下两条断言在 Qt 口径下恒空（本机 Qt 6.8.3 探针：组外按钮
       setChecked → checkedButton() 仍 null、checkedId() 仍 -1；先以
       id=2 登记再 setChecked → checkedButton()==该按钮、checkedId()==2，
       且先选中的成员不被反选）。 */
    XButtonGroup_addButton(loose, (XAbstractButton*)n2, 2);
    XAbstractButton_setChecked((XAbstractButton*)n2, true);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)n1));
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)n2));
    XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)n2);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), 2);

    /* 对向锁：从未登记的组外按钮 setChecked 不写本组 tracked，只是自己
       选中（qabstractbutton.cpp:196-209 的 `if (group)` 门）——组内
       checkedButton/checkedId 原样。 */
    {
        XPushButton* n3 = xbg_makeButton("组外");
        XQ_REQUIRE(n3 != NULL);
        XAbstractButton_setChecked((XAbstractButton*)n3, true);
        XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)n3));
        XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)n2);
        XQ_EQ_I64(XButtonGroup_checkedId(loose), 2);
        XClassDelete((XClass*)n3);
    }

    XClassDelete((XClass*)n1);
    XClassDelete((XClass*)n2);
    XClassDelete((XClass*)loose);

    /* 互斥组对照：同场景（先选中、后登记）tracked 立即落位 —— 互斥
       路径不得随本次修复改变。 */
    {
        XButtonGroup* tight = XButtonGroup_create(NULL);
        XPushButton* t1;
        XQ_REQUIRE(tight != NULL);
        t1 = xbg_makeButton("丙");
        XQ_REQUIRE(t1 != NULL);
        XQ_REQUIRE(XButtonGroup_exclusive(tight));
        XAbstractButton_setChecked((XAbstractButton*)t1, true);
        XButtonGroup_addButton(tight, (XAbstractButton*)t1, 5);
        XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)t1));
        XQ_CHECK(XButtonGroup_checkedButton(tight) == (XAbstractButton*)t1);
        XQ_EQ_I64(XButtonGroup_checkedId(tight), 5);
        XClassDelete((XClass*)t1);
        XClassDelete((XClass*)tight);
    }
}

/* ==================== ④ setId 对非成员按钮也写映射（Qt 无成员校验） ==================== */

XQ_TEST(XButtonGroup, setIdOnNonMemberWritesMapping)
{
    XButtonGroup* group = XButtonGroup_create(NULL);
    XPushButton* member;
    XPushButton* outsider;
    XPushButton* member2;

    XQ_REQUIRE(group != NULL);
    member = xbg_makeButton("内");
    outsider = xbg_makeButton("外");
    member2 = xbg_makeButton("再");
    XQ_REQUIRE(member != NULL && outsider != NULL && member2 != NULL);

    XButtonGroup_addButton(group, (XAbstractButton*)member, 3);

    /* Qt setId 不校验成员（qbuttongroup.cpp:288-293：
       `if (button && id != -1) d->mapping[button] = id;`）=> 非成员也写映射：
       id() 返回所设值、button(id) 返回该按钮。旧实现非成员直接忽略
       （id 仍 -1、button(id) 仍 NULL）——本段即回归锁。 */
    XButtonGroup_setId(group, (XAbstractButton*)outsider, 8);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), 8);
    XQ_CHECK(XButtonGroup_button(group, 8) == (XAbstractButton*)outsider);
    XQ_EQ_I64(xbg_count(group), 1); /* 非成员不进入成员表 */

    /* QHash 按键唯一：同一非成员重复 setId 覆盖旧值。 */
    XButtonGroup_setId(group, (XAbstractButton*)outsider, 9);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), 9);
    XQ_CHECK(XButtonGroup_button(group, 8) == NULL);
    XQ_CHECK(XButtonGroup_button(group, 9) == (XAbstractButton*)outsider);

    /* 保留哨兵 -1 对非成员同样不写（qbuttongroup.cpp:291）。 */
    XButtonGroup_setId(group, (XAbstractButton*)outsider, -1);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), 9);

    /* 同一 id 与成员冲突：成员体优先（Qt 的 QHash 多值命中顺序未定义，
       本库取成员优先的确定性口径）。 */
    XButtonGroup_setId(group, (XAbstractButton*)outsider, 3);
    XQ_CHECK(XButtonGroup_button(group, 3) == (XAbstractButton*)member);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), 3);

    /* 非成员登记为成员 => 旁表条目被覆写（qbuttongroup.cpp:220
       `d->mapping[button] = id;`）：旧 id 不再解析到该按钮。 */
    XButtonGroup_setId(group, (XAbstractButton*)outsider, 17);
    XButtonGroup_addButton(group, (XAbstractButton*)outsider, 21);
    XQ_EQ_I64(xbg_count(group), 2);
    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)outsider), 21);
    XQ_CHECK(XButtonGroup_button(group, 17) == NULL);
    XQ_CHECK(XButtonGroup_button(group, 21) == (XAbstractButton*)outsider);

    /* Qt 映射参与自动 id 推进（qbuttongroup.cpp:214 对整张 mapping 取
       min_element）：非成员 setId 的负值同样计入。旧实现只看成员 id
       （成员 {3,21} 的最小值 >= 0 => 自动 -2），本段锁 -6。 */
    {
        XPushButton* orphan = xbg_makeButton("负");
        XQ_REQUIRE(orphan != NULL);
        XButtonGroup_setId(group, (XAbstractButton*)orphan, -5);
        XButtonGroup_addButton(group, (XAbstractButton*)member2, -1);
        XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)member2), -6);
        /* 非成员销毁 => 旁表条目随之摘除，button(id) 不得返回悬垂指针。 */
        XQ_CHECK(XButtonGroup_button(group, -5) == (XAbstractButton*)orphan);
        XClassDelete((XClass*)orphan);
        XQ_CHECK(XButtonGroup_button(group, -5) == NULL);
    }

    /* 同一按钮已有旁表条目时，Qt 在**覆写前**取 min（qbuttongroup.cpp:
       213-221：先 min_element(mapping) 再 mapping[button] = ...）⇒ 该按钮
       的原旁表 id 参与本次自动推进：mapping {o:-4} => o 自动 -5。旧实现
       （非成员 setId 被忽略）会给 -2——本段即回归锁。 */
    {
        XButtonGroup* g2 = XButtonGroup_create(NULL);
        XPushButton* o = xbg_makeButton("覆");
        XQ_REQUIRE(g2 != NULL);
        XQ_REQUIRE(o != NULL);
        XButtonGroup_setId(g2, (XAbstractButton*)o, -4);
        XButtonGroup_addButton(g2, (XAbstractButton*)o, -1);
        XQ_EQ_I64(XButtonGroup_id(g2, (XAbstractButton*)o), -5);
        XQ_EQ_I64(xbg_count(g2), 1);
        XClassDelete((XClass*)o);
        XClassDelete((XClass*)g2);
    }

    /* removeButton 只清**成员**映射（qbuttongroup.cpp:238-242 的
       `if (button->d_func()->group == this)` 门）：非成员条目保持。 */
    {
        XPushButton* loose = xbg_makeButton("旁");
        XQ_REQUIRE(loose != NULL);
        XButtonGroup_setId(group, (XAbstractButton*)loose, 30);
        XButtonGroup_removeButton(group, (XAbstractButton*)loose);
        XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)loose), 30);
        XQ_CHECK(XButtonGroup_button(group, 30) == (XAbstractButton*)loose);
        XClassDelete((XClass*)loose);
        XQ_CHECK(XButtonGroup_button(group, 30) == NULL);
    }

    XClassDelete((XClass*)member);
    XClassDelete((XClass*)outsider);
    XClassDelete((XClass*)member2);
    XClassDelete((XClass*)group);
}

/* ==================== ⑤ 非互斥组取消选中回落其余选中成员 ==================== */

XQ_TEST(XButtonGroup, nonExclusiveUncheckFallsBackToCheckedMember)
{
    XButtonGroup* loose = XButtonGroup_create(NULL);
    XPushButton* a;
    XPushButton* b;

    XQ_REQUIRE(loose != NULL);
    a = xbg_makeButton("甲");
    b = xbg_makeButton("乙");
    XQ_REQUIRE(a != NULL && b != NULL);
    XButtonGroup_setExclusive(loose, false);
    XButtonGroup_addButton(loose, (XAbstractButton*)a, 4);
    XButtonGroup_addButton(loose, (XAbstractButton*)b, 5);

    XAbstractButton_setChecked((XAbstractButton*)a, true);
    XAbstractButton_setChecked((XAbstractButton*)b, true);
    XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)b);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), 5);

    /* Qt：非互斥组当前 tracked 按钮被取消选中时调 detectCheckedButton
       （qabstractbutton.cpp:593-599 -> qbuttongroup.cpp:11-23）：跳过刚
       取消者，回落第一个仍选中的成员。旧实现直接置 NULL
       （checkedButton NULL / checkedId -1）——本段即回归锁。 */
    XAbstractButton_setChecked((XAbstractButton*)b, false);
    XQ_CHECK(!XAbstractButton_isChecked((XAbstractButton*)b));
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)a));
    XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)a);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), 4);

    /* 再取消最后一个选中者 => 无候选，落空（Qt detectCheckedButton 扫完
       全表仍无命中）。 */
    XAbstractButton_setChecked((XAbstractButton*)a, false);
    XQ_CHECK(XButtonGroup_checkedButton(loose) == NULL);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), -1);

    /* 互斥组对照：tracked 选中按钮不可经 setChecked(false) 反选
       （qabstractbutton.cpp:593-598 的守卫），确保本次修复未破坏
       互斥路径。 */
    {
        XButtonGroup* tight = XButtonGroup_create(NULL);
        XPushButton* t;
        XQ_REQUIRE(tight != NULL);
        t = xbg_makeButton("丙");
        XQ_REQUIRE(t != NULL);
        XButtonGroup_addButton(tight, (XAbstractButton*)t, 6);
        XAbstractButton_setChecked((XAbstractButton*)t, true);
        XAbstractButton_setChecked((XAbstractButton*)t, false);
        XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)t));
        XQ_CHECK(XButtonGroup_checkedButton(tight) == (XAbstractButton*)t);
        XQ_EQ_I64(XButtonGroup_checkedId(tight), 6);
        XClassDelete((XClass*)t);
        XClassDelete((XClass*)tight);
    }

    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
    XClassDelete((XClass*)loose);
}

/* ==================== ⑥ 非互斥组成员销毁回落其余选中成员 ==================== */

XQ_TEST(XButtonGroup, nonExclusiveDestroyFallsBackToCheckedMember)
{
    XButtonGroup* loose = XButtonGroup_create(NULL);
    XPushButton* a;
    XPushButton* b;

    XQ_REQUIRE(loose != NULL);
    a = xbg_makeButton("甲");
    b = xbg_makeButton("乙");
    XQ_REQUIRE(a != NULL && b != NULL);
    XButtonGroup_setExclusive(loose, false);
    XButtonGroup_addButton(loose, (XAbstractButton*)a, 4);
    XButtonGroup_addButton(loose, (XAbstractButton*)b, 5);

    XAbstractButton_setChecked((XAbstractButton*)a, true);
    XAbstractButton_setChecked((XAbstractButton*)b, true);
    XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)b);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), 5);

    /* Qt：~QAbstractButton（qabstractbutton.cpp:446-453）→ removeButton
       （qbuttongroup.cpp:232-243）先 detectCheckedButton 再摘成员；非互斥组
       跳过被销毁者回落到第一个仍选中的成员。旧实现直接置 NULL
       （checkedButton NULL / checkedId -1）——本段即回归锁。 */
    XClassDelete((XClass*)b);
    XQ_EQ_I64(xbg_count(loose), 1);
    XQ_CHECK(XButtonGroup_checkedButton(loose) == (XAbstractButton*)a);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), 4);

    /* 再销毁最后一个选中成员 => 无候选，落空。 */
    XClassDelete((XClass*)a);
    XQ_CHECK(XButtonGroup_checkedButton(loose) == NULL);
    XQ_EQ_I64(XButtonGroup_checkedId(loose), -1);
    XQ_EQ_I64(xbg_count(loose), 0);

    XClassDelete((XClass*)loose);

    /* 互斥组对照：销毁 tracked 成员 => detectCheckedButton 直接落空，不得
       回落（本次修复不得改变互斥路径）。 */
    {
        XButtonGroup* tight = XButtonGroup_create(NULL);
        XPushButton* t;
        XQ_REQUIRE(tight != NULL);
        t = xbg_makeButton("丙");
        XQ_REQUIRE(t != NULL);
        XButtonGroup_addButton(tight, (XAbstractButton*)t, 6);
        XAbstractButton_setChecked((XAbstractButton*)t, true);
        XQ_CHECK(XButtonGroup_checkedButton(tight) == (XAbstractButton*)t);
        XClassDelete((XClass*)t);
        XQ_CHECK(XButtonGroup_checkedButton(tight) == NULL);
        XQ_EQ_I64(XButtonGroup_checkedId(tight), -1);
        XClassDelete((XClass*)tight);
    }
}

/* ==================== ⑦ addButton 仅 -1 自动分配，其余负值显式写入 ==================== */

XQ_TEST(XButtonGroup, addButtonNegativeIdExplicit)
{
    XButtonGroup* group = XButtonGroup_create(NULL);
    XPushButton* seed;
    XPushButton* neg;

    XQ_REQUIRE(group != NULL);
    seed = xbg_makeButton("种");
    neg = xbg_makeButton("负二");
    XQ_REQUIRE(seed != NULL && neg != NULL);

    /* 先放一个 -5 的映射：若 addButton(-2) 走自动分配分支会得到 -6。
       Qt 仅 id == -1 自动（qbuttongroup.cpp:213-221），-2 按显式 id 写。 */
    XButtonGroup_setId(group, (XAbstractButton*)seed, -5);
    XButtonGroup_addButton(group, (XAbstractButton*)neg, -2);

    XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)neg), -2);
    XQ_CHECK(XButtonGroup_button(group, -2) == (XAbstractButton*)neg);
    /* 旧行为（id<0 一律自动）会落 -6 —— 本段即回归锁。 */
    XQ_CHECK(XButtonGroup_button(group, -6) == NULL);
    XQ_EQ_I64(xbg_count(group), 1);

    /* -1 仍走自动分配（min=-5 -> -6），不得被上条改动影响。 */
    {
        XPushButton* autoNeg = xbg_makeButton("自动");
        XQ_REQUIRE(autoNeg != NULL);
        XButtonGroup_addButton(group, (XAbstractButton*)autoNeg, -1);
        XQ_EQ_I64(XButtonGroup_id(group, (XAbstractButton*)autoNeg), -6);
        XClassDelete((XClass*)autoNeg);
    }

    /* setId(-2) 按显式 id 写入并回读（Qt: id != -1 即写），用独立组避开
       上面成员 neg 的 -2 冲突。 */
    {
        XButtonGroup* g2 = XButtonGroup_create(NULL);
        XPushButton* s = xbg_makeButton("设负二");
        XQ_REQUIRE(g2 != NULL && s != NULL);
        XButtonGroup_setId(g2, (XAbstractButton*)s, -2);
        XQ_EQ_I64(XButtonGroup_id(g2, (XAbstractButton*)s), -2);
        XQ_CHECK(XButtonGroup_button(g2, -2) == (XAbstractButton*)s);
        XClassDelete((XClass*)s);
        XClassDelete((XClass*)g2);
    }

    XClassDelete((XClass*)seed);
    XClassDelete((XClass*)neg);
    XClassDelete((XClass*)group);
}

/* ==================== ⑧ 四对信号发射顺序：id 先、button 后 ==================== */

/*
 * Qt 6.8 qabstractbutton.cpp:377-429 的四个私有 emit*：发完按钮自身信号后，
 * 在 `if (guard && group)` 内 **先** `emit group->idXxx(...)`，**再**
 * `emit group->buttonXxx(...)`。本机 Qt 探针同口径。
 * 旧 X 实现四个桥槽均 button 先、id 后 —— 本用例直发按钮四路信号、按到达
 * 顺序记录组的八路信号，逐对比对 id 先；旧行为会得到 "bcic" 等串而变红。
 */
static char g_xbgOrder[64];
static int  g_xbgOrderLen;

static void xbg_resetOrder(void)
{
    g_xbgOrder[0] = '\0';
    g_xbgOrderLen = 0;
}

static void xbg_push(char a, char b)
{
    if (g_xbgOrderLen + 2 < (int)sizeof(g_xbgOrder)) {
        g_xbgOrder[g_xbgOrderLen++] = a;
        g_xbgOrder[g_xbgOrderLen++] = b;
        g_xbgOrder[g_xbgOrderLen] = '\0';
    }
}

/* 标签：id* = i+序号，button* = b+序号；只记到达序，不取载荷。 */
static void xbg_recIdClicked(XObject* r, XVarList* a)    { (void)r; (void)a; xbg_push('i','c'); }
static void xbg_recBtnClicked(XObject* r, XVarList* a)   { (void)r; (void)a; xbg_push('b','c'); }
static void xbg_recIdPressed(XObject* r, XVarList* a)    { (void)r; (void)a; xbg_push('i','p'); }
static void xbg_recBtnPressed(XObject* r, XVarList* a)   { (void)r; (void)a; xbg_push('b','p'); }
static void xbg_recIdReleased(XObject* r, XVarList* a)   { (void)r; (void)a; xbg_push('i','r'); }
static void xbg_recBtnReleased(XObject* r, XVarList* a)  { (void)r; (void)a; xbg_push('b','r'); }
static void xbg_recIdToggled(XObject* r, XVarList* a)    { (void)r; (void)a; xbg_push('i','t'); }
static void xbg_recBtnToggled(XObject* r, XVarList* a)   { (void)r; (void)a; xbg_push('b','t'); }

static void xbg_hookOrder(XButtonGroup* group)
{
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_idClicked_signal(NULL, 0),
                    (XObject*)group, xbg_recIdClicked, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_buttonClicked_signal(NULL, NULL),
                    (XObject*)group, xbg_recBtnClicked, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_idPressed_signal(NULL, 0),
                    (XObject*)group, xbg_recIdPressed, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_buttonPressed_signal(NULL, NULL),
                    (XObject*)group, xbg_recBtnPressed, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_idReleased_signal(NULL, 0),
                    (XObject*)group, xbg_recIdReleased, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_buttonReleased_signal(NULL, NULL),
                    (XObject*)group, xbg_recBtnReleased, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_idToggled_signal(NULL, 0, false),
                    (XObject*)group, xbg_recIdToggled, XConnectionType_Direct);
    XObject_connect((XObject*)group,
                    (size_t)XButtonGroup_buttonToggled_signal(NULL, NULL, false),
                    (XObject*)group, xbg_recBtnToggled, XConnectionType_Direct);
}

XQ_TEST(XButtonGroup, idSignalsEmitBeforeButtonSignals)
{
    XButtonGroup* group = XButtonGroup_create(NULL);
    XPushButton* button = xbg_makeButton("顺序");
    XQ_REQUIRE(group != NULL && button != NULL);
    XButtonGroup_addButton(group, (XAbstractButton*)button, 7);
    xbg_hookOrder(group);

    /* clicked：Qt emitClicked -> idClicked 先、buttonClicked 后。 */
    xbg_resetOrder();
    XAbstractButton_clicked_signal((XAbstractButton*)button, false);
    XQ_EQ_STR(g_xbgOrder, "icbc");

    /* pressed：Qt emitPressed -> idPressed 先、buttonPressed 后。 */
    xbg_resetOrder();
    XAbstractButton_pressed_signal((XAbstractButton*)button);
    XQ_EQ_STR(g_xbgOrder, "ipbp");

    /* released：Qt emitReleased -> idReleased 先、buttonReleased 后。 */
    xbg_resetOrder();
    XAbstractButton_released_signal((XAbstractButton*)button);
    XQ_EQ_STR(g_xbgOrder, "irbr");

    /* toggled：桥槽同时维护 tracked；checked=true 合法。 */
    xbg_resetOrder();
    XAbstractButton_toggled_signal((XAbstractButton*)button, true);
    XQ_EQ_STR(g_xbgOrder, "itbt");

    XClassDelete((XClass*)button);
    XClassDelete((XClass*)group);
}

#endif /* XGUI_ON && XABSTRACTBUTTON_ON && XBUTTONGROUP_ON */
