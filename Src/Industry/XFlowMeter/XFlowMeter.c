
/**
 * @file       XFlowMeter.c
 * @brief      电磁流量计设备抽象实现。
 * @details    [2026-12-06 XIoData 第 4 代] 数据流只剩一条：组 blockUpdated
 *             （按块过滤）→ 本类把 22 个点读一遍、整拍重算 → 变化才发
 *             valueChanged / alarmChanged；质量一律问 XIoDataGroup
 *             （按块判，门限 = max(块声明基线, 实际刷新周期 × 3)），本类
 *             订阅组 qualityChanged 在翻转沿转发，**没有自己的陈旧定时器**。
 *
 *             [32 位拼装与「同帧一致」]
 *             瞬时流量/流速/百分比/电导比/正反向累积量都是 32 位量，占连续
 *             两个寄存器（高字在前）。拼装：
 *                 bits = ((uint32_t)hi << 16) | lo;
 *             Float 用 memcpy 到 float（避免严格别名 UB），Long 直接当 uint32。
 *             两个字**从点缓存读**（第 4 代起点是解码后的工程字，U16 直通）：
 *             块更新通知到达时该块全部点已解码完毕，同一帧的字同源，不会再
 *             出现「新高位 + 旧低位」的中间态。旧实现经链路读原始字的特例
 *             与「同步链路」分支已删除——设备层不认识链路。
 *
 *             [本型号声明表]
 *             寄存器布局与编码是设备侧事实，以静态声明表导出
 *             （XFlowMeter_ioTable）：一块 = 一帧（变量区 22 个寄存器 = 44
 *             字节），点 = role → 块内偏移 + 数据描述（U16 字点 / 位域点）。
 *             块的原生地址是协议中立的「远端寄存器窗口」描述，本文件不出现
 *             任何具体协议的名字。
 */
#include "XFlowMeter.h"

#if XINDUSTRY_ON && XFLOW_METER_ON

#include <string.h>
#include "XMemory.h"
#include "XDateTime.h"

/* ==================== 本型号声明表（导出） ==================== */

/** @brief 本型号手册变量区窗口：0x1010 起连续 22 个寄存器（一帧一读）。 */
static const XFlowMeterRegWindow s_flowWindow = {
    0x1010u, (uint16_t)XFlowMeterRole_Count
};

/** @brief 块声明：一块 = 一帧；期望周期 1s、陈旧基线 5s（旧设备层缺省值）。 */
static const XIoBlockSpec s_flowBlocks[] = {
    { 0, "flow", 44, 1000, 5000, &s_flowWindow },
};

/**
 * @brief 点声明：role → 块内字节偏移 + 数据描述。
 * @note  多字量各拆两个 U16 字点（寄存器大端，高字在前），32 位拼装在本类；
 *        单位是 U16 码点；四个报警是**位域点**（寄存器低字节的 bit0，
 *        1=报警），用 XIO_BITS 声明——解码进点是布尔，设备层不再逐字判断。
 */
static const XIoPointSpec s_flowPoints[] = {
    /* 瞬时流量（Float，寄存器 0x1010~0x1011） */
    { XFlowMeterRole_InstantFlowHi,   0,  0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "flowHi"      },
    { XFlowMeterRole_InstantFlowLo,   0,  2, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "flowLo"      },
    /* 瞬时流速（Float，寄存器 0x1012~0x1013） */
    { XFlowMeterRole_InstantSpeedHi,  0,  4, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "speedHi"     },
    { XFlowMeterRole_InstantSpeedLo,  0,  6, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "speedLo"     },
    /* 流量百分比（Float，寄存器 0x1014~0x1015） */
    { XFlowMeterRole_FlowPercentHi,   0,  8, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "percentHi"   },
    { XFlowMeterRole_FlowPercentLo,   0, 10, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "percentLo"   },
    /* 流体电导比（Float，寄存器 0x1016~0x1017） */
    { XFlowMeterRole_ConductivityHi,  0, 12, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "condHi"      },
    { XFlowMeterRole_ConductivityLo,  0, 14, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "condLo"      },
    /* 正向累积整数（Long，寄存器 0x1018~0x1019）与小数（Float，0x101A~0x101B） */
    { XFlowMeterRole_ForwardIntHi,    0, 16, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "fwdIntHi"    },
    { XFlowMeterRole_ForwardIntLo,    0, 18, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "fwdIntLo"    },
    { XFlowMeterRole_ForwardFracHi,   0, 20, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "fwdFracHi"   },
    { XFlowMeterRole_ForwardFracLo,   0, 22, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "fwdFracLo"   },
    /* 反向累积整数（Long，寄存器 0x101C~0x101D）与小数（Float，0x101E~0x101F） */
    { XFlowMeterRole_ReverseIntHi,    0, 24, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "revIntHi"    },
    { XFlowMeterRole_ReverseIntLo,    0, 26, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "revIntLo"    },
    { XFlowMeterRole_ReverseFracHi,   0, 28, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "revFracHi"   },
    { XFlowMeterRole_ReverseFracLo,   0, 30, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "revFracLo"   },
    /* 单位码（U16，寄存器 0x1020 / 0x1021）：随数据上行，不做编译期假设。 */
    { XFlowMeterRole_InstantFlowUnit, 0, 32, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "flowUnit"    },
    { XFlowMeterRole_TotalUnit,       0, 34, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "totalUnit"   },
    /* 四个报警（寄存器 0x1022~0x1025）：低字节的 bit0，1=报警，位域声明。 */
    { XFlowMeterRole_UpperAlarm,      0, 37, XIoAccess_Read, XIO_BITS(0, 1),          "alarmUpper"  },
    { XFlowMeterRole_LowerAlarm,      0, 39, XIoAccess_Read, XIO_BITS(0, 1),          "alarmLower"  },
    { XFlowMeterRole_EmptyAlarm,      0, 41, XIoAccess_Read, XIO_BITS(0, 1),          "alarmEmpty"  },
    { XFlowMeterRole_SystemAlarm,     0, 43, XIoAccess_Read, XIO_BITS(0, 1),          "alarmSystem" }
};

/* 编译期断言（负数组长度 typedef，C99 两家编译器都生效）：点声明必须把
 * 22 个语义槽全部覆盖——漏一行会让该 role 永远取不到点（装配期无感）。 */
typedef char XFlowMeterPointTableAssert[
    (sizeof(s_flowPoints) / sizeof(s_flowPoints[0])) == (size_t)XFlowMeterRole_Count ? 1 : -1];

const XIoTable* XFlowMeter_ioTable(void)
{
    static const XIoTable s_flowTable = {
        "电磁流量计", s_flowBlocks, 1, s_flowPoints, (int)XFlowMeterRole_Count
    };
    return &s_flowTable;
}

/* ==================== 内部辅助 ==================== */

/** @brief 订阅槽前向声明：解挂的断开坐标需要引用。 */
static void VXFlowMeter_onBlockUpdated(XObject* receiver, XVarList* args);
static void VXFlowMeter_onQualityChanged(XObject* receiver, XVarList* args);

/**
 * @brief 量与「高字 role / 低字 role」的对应表（表驱动，避免散落魔数）。
 */
typedef struct XFlowMeterQuantityRole {
    XFlowMeterRole m_hiRole;   /**< 高字 role。 */
    XFlowMeterRole m_loRole;   /**< 低字 role（必须 = m_hiRole + 1）。 */
    bool m_isFloat;            /**< true=IEEE754 单精度；false=32 位无符号整数。 */
} XFlowMeterQuantityRole;

static const XFlowMeterQuantityRole s_quantityRoles[XFlowMeterQuantity_Count] = {
    /* 瞬时流量      */ { XFlowMeterRole_InstantFlowHi,  XFlowMeterRole_InstantFlowLo,  true  },
    /* 瞬时流速      */ { XFlowMeterRole_InstantSpeedHi, XFlowMeterRole_InstantSpeedLo, true  },
    /* 流量百分比    */ { XFlowMeterRole_FlowPercentHi,  XFlowMeterRole_FlowPercentLo,  true  },
    /* 流体电导比    */ { XFlowMeterRole_ConductivityHi, XFlowMeterRole_ConductivityLo, true  },
    /* 正向累积量    */ { XFlowMeterRole_ForwardIntHi,   XFlowMeterRole_ForwardIntLo,   false },
    /* 反向累积量    */ { XFlowMeterRole_ReverseIntHi,   XFlowMeterRole_ReverseIntLo,   false }
};

/**
 * @brief 读一个字点（U16 直通）的当前值。
 * @return 点存在且已有值返回 true。
 */
static bool flowMeterReadWord(const XFlowMeter* self, XFlowMeterRole role,
                              uint32_t* outWord)
{
    const XIoPoint* pt;
    if (!self || !outWord) return false;
    pt = self->m_points[role];
    if (!pt || !XIoPoint_valueIsNumeric(pt)) return false;
    *outWord = XVariant_toUint32(XIoPoint_value_const(pt));
    return true;
}

/**
 * @brief 从两个 16 位字点拼出一个量的物理值（同一帧的快照）。
 * @return 该量两个字都可读返回 true。
 * @note 高字在前、大端拼接（协议口径）；同时刻由「一块 = 一帧」保证。
 */
static bool flowMeterAssemble(const XFlowMeter* self, int q, double* outValue)
{
    const XFlowMeterQuantityRole* qr = &s_quantityRoles[q];
    uint32_t hi = 0;
    uint32_t lo = 0;
    uint32_t bits;

    if (!self->m_pairBound[q]) return false;
    if (!flowMeterReadWord(self, qr->m_hiRole, &hi)) return false;
    if (!flowMeterReadWord(self, qr->m_loRole, &lo)) return false;

    bits = ((hi & 0xFFFFu) << 16) | (lo & 0xFFFFu);
    if (qr->m_isFloat) {
        float f;
        XMemcpy(&f, &bits, sizeof(f));
        *outValue = (double)f;
    } else {
        *outValue = (double)bits;
    }
    return true;
}

/**
 * @brief 读一个报警位点（位域，解码即布尔）。
 * @return 位已置（报警）返回 true；点缺失或无值返回 false。
 */
static bool flowMeterReadAlarm(const XFlowMeter* self, XFlowMeterRole role)
{
    const XIoPoint* pt;
    if (!self) return false;
    pt = self->m_points[role];
    if (!pt || !XIoPoint_valueIsNumeric(pt)) return false;
    return XVariant_toBool(XIoPoint_value_const(pt));
}

/**
 * @brief 读设备侧质量：第一个已绑定 role 所在块的质量（块上点共享）。
 * @return 块质量为 Good 返回 true；未挂接/无点/质量非 Good 返回 false。
 * @note  陈旧判定只在通道组做（门限随块声明基线与实际刷新周期算），本类
 *        不再自己计时刻——这是把旧设备层陈旧定时器删掉的依据。
 */
static bool flowMeterQuality(const XFlowMeter* self)
{
    int i;
    if (!self->m_group) return false;
    for (i = 0; i < (int)XFlowMeterRole_Count; ++i) {
        if (self->m_points[i])
            return XIoDataGroup_isGood(self->m_group, (uint16_t)i);
    }
    return false;
}

/**
 * @brief 质量发布：翻转沿发 qualityChanged（块数据拍与组质量拍共用）。
 */
static void flowMeterPublishQuality(XFlowMeter* self)
{
    bool q = flowMeterQuality(self);
    if (self->m_quality == q) return;
    self->m_quality = q;
    XFlowMeter_qualityChanged_signal(self, q);
}

/**
 * @brief 报警发布：位变化才发 alarmChanged。
 */
static void flowMeterPublishAlarms(XFlowMeter* self)
{
    if (self->m_publishedAlarms == self->m_alarmBits) return;
    self->m_publishedAlarms = self->m_alarmBits;
    XFlowMeter_alarmChanged_signal(self, (int)self->m_alarmBits);
}

/**
 * @brief 整拍重算：把 22 个点读一遍，重算全部量/单位/报警，变化才发信号。
 * @note 任一属于本设备的块更新到达即触发整拍重算——一块 = 一帧，此时该块
 *       全部点已解码完毕，多字量的两个字必然同帧同源。
 * @note 值的比较与缓存更新在一趟里完成，**信号只在全部算完之后按「有变化
 *       才发」发射**：一次刷新最多 1 个 valueChanged（量号 = Count 表示整帧
 *       快照，见 XFlowMeter_valueChanged_signal 说明），不逐量重复发射。
 */
static void flowMeterRefresh(XFlowMeter* self)
{
    int q;
    int i;
    bool any = false;
    bool changed = false;

    if (!self->m_group) return;

    /* 物理量（32 位，成对拼装；两个字都已是本帧值）。 */
    for (q = 0; q < (int)XFlowMeterQuantity_Count; ++q) {
        double v = 0.0;
        if (!flowMeterAssemble(self, q, &v)) continue;
        any = true;
        if (self->m_values[q] != v) {
            self->m_values[q] = v;
            changed = true;
        }
    }
    if (!any) return;

    /* 单字字段（单位码）与多字量共用同一张点表，按 role 直接取。 */
    {
        uint32_t code = 0;
        if (flowMeterReadWord(self, XFlowMeterRole_InstantFlowUnit, &code))
            self->m_flowUnitCode = (uint16_t)code;
        if (flowMeterReadWord(self, XFlowMeterRole_TotalUnit, &code))
            self->m_totalUnitCode = (uint16_t)code;
    }

    /* 报警（四个位域点 → 位掩码）。位序与 XFlowMeterAlarm 一致。 */
    {
        static const XFlowMeterRole alarmRoles[4] = {
            XFlowMeterRole_UpperAlarm, XFlowMeterRole_LowerAlarm,
            XFlowMeterRole_EmptyAlarm, XFlowMeterRole_SystemAlarm
        };
        uint8_t bits = 0;
        for (i = 0; i < 4; ++i) {
            if (flowMeterReadAlarm(self, alarmRoles[i]))
                bits |= (uint8_t)(1u << i);
        }
        self->m_alarmBits = bits;
    }

    self->m_lastChangeMs = XDateTime_currentMSecsSinceEpoch();
    self->m_received = true;
    if (changed)
        XFlowMeter_valueChanged_signal(self, (int)XFlowMeterQuantity_Count, 0.0);
    flowMeterPublishAlarms(self);
    flowMeterPublishQuality(self);
}

/**
 * @brief 判断某块的更新是否属于本设备（块上任一 role 属我即算）。
 */
static bool flowMeterOwnsBlock(const XFlowMeter* self, uint16_t blockId)
{
    int i;
    for (i = 0; i < (int)XFlowMeterRole_Count; ++i) {
        if (self->m_points[i] &&
            XIoPoint_blockId(self->m_points[i]) == blockId)
            return true;
    }
    return false;
}

/**
 * @brief 内部解挂（detach 与 deinit 共用）。
 */
static void flowMeterDetachInternal(XFlowMeter* self)
{
    int i;
    if (!self->m_group) return;
    if (self->m_signalAttached) {
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXFlowMeter_onBlockUpdated);
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)self, VXFlowMeter_onQualityChanged);
        self->m_signalAttached = false;
    }
    for (i = 0; i < (int)XFlowMeterRole_Count; ++i) self->m_points[i] = NULL;
    for (i = 0; i < (int)XFlowMeterQuantity_Count; ++i) self->m_pairBound[i] = false;

    /* 失去数据沿：质量转无效、报警清零（调用方可见的可见性收敛）。 */
    if (self->m_quality) {
        self->m_quality = false;
        XFlowMeter_qualityChanged_signal(self, false);
    }
    if (self->m_publishedAlarms != 0u) {
        self->m_publishedAlarms = 0u;
        self->m_alarmBits = 0u;
        XFlowMeter_alarmChanged_signal(self, 0);
    } else {
        self->m_alarmBits = 0u;
    }
    self->m_group = NULL;
}

/* ==================== 组信号槽（经 connect 连接，receiver=设备） ==================== */

/**
 * @brief 组块更新槽：块属于本设备才整拍重算（一帧一次，不再逐 role）。
 * @param receiver 连接的接收者（即本设备）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 */
static void VXFlowMeter_onBlockUpdated(XObject* receiver, XVarList* args)
{
    XFlowMeter* self;
    uint16_t blockId;

    if (!receiver || !args) return;
    self = (XFlowMeter*)receiver;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    if (!flowMeterOwnsBlock(self, blockId)) return;
    flowMeterRefresh(self);
}

/**
 * @brief 组质量变化槽：块的陈旧/离线在组里判，翻转沿经本设备转发。
 * @param args 信号参数（uint16_t blockId, int quality）。
 * @return 无。
 * @note 质量数值不直接采用：统一按组实时查询取本设备口径（首个已绑定
 *       role 所在块），翻转沿才发——与数据拍共用同一条发布路径。
 */
static void VXFlowMeter_onQualityChanged(XObject* receiver, XVarList* args)
{
    XFlowMeter* self;
    uint16_t blockId;
    int quality;

    if (!receiver || !args) return;
    self = (XFlowMeter*)receiver;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    quality = XVarList_arg(args, int);
    (void)quality;
    if (!flowMeterOwnsBlock(self, blockId)) return;
    flowMeterPublishQuality(self);
}

static void VXFlowMeter_deinit(XObject* obj)
{
    XFlowMeter* self = (XFlowMeter*)obj;

    if (!self) return;
    flowMeterDetachInternal(self);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XFlowMeter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XFlowMeter)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXFlowMeter_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XFlowMeter_init(XFlowMeter* obj)
{
    int i;
    if (!obj) return;
    XMemset(obj, 0, sizeof(XFlowMeter));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XFlowMeter);
    obj->m_group = NULL;
    for (i = 0; i < (int)XFlowMeterRole_Count; ++i) obj->m_points[i] = NULL;
    for (i = 0; i < (int)XFlowMeterQuantity_Count; ++i) {
        obj->m_pairBound[i] = false;
        obj->m_values[i] = 0.0;
    }
    obj->m_flowUnitCode = (uint16_t)XFlowMeterFlowUnit_Unknown;
    obj->m_totalUnitCode = (uint16_t)XFlowMeterTotalUnit_Unknown;
    obj->m_alarmBits = 0u;
    obj->m_received = false;
    obj->m_lastChangeMs = 0;
    obj->m_staleMs = 0u;
    obj->m_signalAttached = false;
    obj->m_quality = false;
    obj->m_publishedAlarms = 0u;
}

XFlowMeter* XFlowMeter_create(void)
{
    XFlowMeter* obj = (XFlowMeter*)XMemory_calloc(
        1, sizeof(XFlowMeter), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XFlowMeter_init(obj);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 装配 ==================== */

bool XFlowMeter_attach(XFlowMeter* self, XIoDataGroup* group)
{
    XConnection* connData;
    XConnection* connQuality;
    int q;
    int i;
    bool anyPair = false;

    if (ISNULL(self, "XFlowMeter")) return false;
    if (!group) return false;
    if (self->m_group == group) return true;
    flowMeterDetachInternal(self);
    self->m_group = group;

    /* 按 role 取点：22 个量槽全部落在 role 表内（含单位与报警）。 */
    for (i = 0; i < (int)XFlowMeterRole_Count; ++i)
        self->m_points[i] = XIoDataGroup_pointAt(group, (uint16_t)i);

    /* 多字量：两个 role 都在组内才算可解。 */
    for (q = 0; q < (int)XFlowMeterQuantity_Count; ++q) {
        const XFlowMeterQuantityRole* qr = &s_quantityRoles[q];
        self->m_pairBound[q] = (self->m_points[qr->m_hiRole] != NULL) &&
                               (self->m_points[qr->m_loRole] != NULL);
        if (self->m_pairBound[q]) anyPair = true;
    }
    if (!anyPair) {
        /* 一个完整的量都没有：这是装配错误，必须暴露而不是装作挂上了。 */
        flowMeterDetachInternal(self);
        return false;
    }

    /* 订阅组：块更新（数据进）+ 质量变化（陈旧/离线在组里判，这里只转发）。 */
    connData = XObject_connect((XObject*)group,
                                 XSignal(XIoDataGroup_blockUpdated_signal),
                                 (XObject*)self, VXFlowMeter_onBlockUpdated,
                                 XConnectionType_Direct | XConnectionType_RawReceiver);
    connQuality = XObject_connect((XObject*)group,
                                   XSignal(XIoDataGroup_qualityChanged_signal),
                                   (XObject*)self, VXFlowMeter_onQualityChanged,
                                   XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!connData || !connQuality) {
        /* 上一个连接已被 disconnect 收回，无需逐个补偿。 */
        flowMeterDetachInternal(self);
        return false;
    }
    self->m_signalAttached = true;
    flowMeterRefresh(self);             /* 播种：同步读一次落初始快照。 */
    return true;
}

bool XFlowMeter_detach(XFlowMeter* self)
{
    if (ISNULL(self, "XFlowMeter")) return false;
    if (!self->m_group) return false;
    flowMeterDetachInternal(self);
    return true;
}

/* ==================== 配置 ==================== */

bool XFlowMeter_setStaleMs(XFlowMeter* self, uint32_t staleMs)
{
    int i;
    if (ISNULL(self, "XFlowMeter")) return false;
    self->m_staleMs = staleMs;
    /* 陈旧只在通道组判：把基线转发给本设备点所在的块（0=恢复声明值）。
     * 未挂接时只记镜像，挂接后首次设置即落到组上。 */
    if (self->m_group) {
        for (i = 0; i < (int)XFlowMeterRole_Count; ++i) {
            if (self->m_points[i]) {
                (void)XIoDataGroup_setStaleMs(self->m_group,
                                                 XIoPoint_blockId(self->m_points[i]),
                                                 staleMs);
                break;
            }
        }
    }
    return true;
}

uint32_t XFlowMeter_staleMs(const XFlowMeter* self)
{
    if (!self) return 0u;
    return self->m_staleMs;
}

/* ==================== 查询 ==================== */

bool XFlowMeter_value(const XFlowMeter* self, XFlowMeterQuantity quantity,
                      double* outValue)
{
    int q = (int)quantity;
    bool valid;
    if (outValue) *outValue = 0.0;
    if (!self || q < 0 || q >= (int)XFlowMeterQuantity_Count) return false;
    if (!self->m_pairBound[q]) return false;
    valid = flowMeterQuality(self);
    if (valid && outValue) *outValue = self->m_values[q];
    return valid;
}

bool XFlowMeter_isValid(const XFlowMeter* self)
{
    if (!self) return false;
    return flowMeterQuality(self);
}

bool XFlowMeter_lastUpdateMs(const XFlowMeter* self, uint64_t* outMs)
{
    if (outMs) *outMs = 0;
    if (!self || !self->m_received) return false;
    if (outMs) *outMs = self->m_lastChangeMs;
    return true;
}

XFlowMeterFlowUnit XFlowMeter_flowUnit(const XFlowMeter* self)
{
    if (!self || !self->m_points[XFlowMeterRole_InstantFlowUnit])
        return XFlowMeterFlowUnit_Unknown;
    if (self->m_flowUnitCode > (uint16_t)XFlowMeterFlowUnit_GPH)
        return XFlowMeterFlowUnit_Unknown;
    return (XFlowMeterFlowUnit)self->m_flowUnitCode;
}

XFlowMeterTotalUnit XFlowMeter_totalUnit(const XFlowMeter* self)
{
    if (!self || !self->m_points[XFlowMeterRole_TotalUnit])
        return XFlowMeterTotalUnit_Unknown;
    /* B 型/511 型为 0~3；C 型 0~11 用高两位表精度档，基础单位仍按低两位解释。 */
    if (self->m_totalUnitCode > (uint16_t)XFlowMeterTotalUnit_USG) {
        uint16_t base = (uint16_t)(self->m_totalUnitCode % 4u);
        return (XFlowMeterTotalUnit)base;
    }
    return (XFlowMeterTotalUnit)self->m_totalUnitCode;
}

void XFlowMeter_unitCodes(const XFlowMeter* self, uint16_t* outFlowCode,
                          uint16_t* outTotalCode)
{
    if (outFlowCode) *outFlowCode = 0;
    if (outTotalCode) *outTotalCode = 0;
    if (!self) return;
    if (outFlowCode) *outFlowCode = self->m_flowUnitCode;
    if (outTotalCode) *outTotalCode = self->m_totalUnitCode;
}

uint8_t XFlowMeter_alarms(const XFlowMeter* self)
{
    if (!self) return 0u;
    return self->m_alarmBits;
}

/* ==================== 信号 ==================== */

/**
 * @brief 发射一个已建参数列表的信号（统一所有权收口）。
 * @details [2026-11-04 实锅] 不能照抄 XEmitSignal 宏的写法：宏把
 *          XVarList_Create(...) 作为**实参**传给有 `m_signalSlot` 守卫的
 *          if，未连接时实参根本不求值、不分配；本类若先显式建列表再传，
 *          无接收者时列表就无人释放（泄漏压测 300 轮即回不了基线）。
 *          故此处统一：无信号槽则就地释放，有则交给 emit。
 */
static void flowMeterEmit(XFlowMeter* self, size_t signal, XVarList* args)
{
    if (!args) return;
    if (!self || !((XObject*)self)->m_signalSlot) {
        XVarList_delete(args);
        return;
    }
    XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

void* XFlowMeter_valueChanged_signal(XFlowMeter* self, int quantity, double value)
{
    int q = quantity;
    double v = value;
    flowMeterEmit(self, (size_t)XFlowMeter_valueChanged_signal,
                  XVarList_Create(XVar(int, q), XVar(double, v)));
    return (void*)(size_t)XFlowMeter_valueChanged_signal;
}

void* XFlowMeter_qualityChanged_signal(XFlowMeter* self, bool valid)
{
    bool v = valid;
    flowMeterEmit(self, (size_t)XFlowMeter_qualityChanged_signal,
                  XVarList_Create(XVar(bool, v)));
    return (void*)(size_t)XFlowMeter_qualityChanged_signal;
}

void* XFlowMeter_alarmChanged_signal(XFlowMeter* self, int bits)
{
    int b = bits;
    flowMeterEmit(self, (size_t)XFlowMeter_alarmChanged_signal,
                  XVarList_Create(XVar(int, b)));
    return (void*)(size_t)XFlowMeter_alarmChanged_signal;
}

void* XFlowMeter_errorOccurred_signal(XFlowMeter* self, int error)
{
    int e = error;
    flowMeterEmit(self, (size_t)XFlowMeter_errorOccurred_signal,
                  XVarList_Create(XVar(int, e)));
    return (void*)(size_t)XFlowMeter_errorOccurred_signal;
}

#endif /* XINDUSTRY_ON && XFLOW_METER_ON */
