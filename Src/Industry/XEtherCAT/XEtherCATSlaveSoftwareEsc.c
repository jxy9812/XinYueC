/**
 * @file       XEtherCATSlaveSoftwareEsc.c
 * @brief      软件 ESC 后端实现（寄存器镜像 / DPRAM / 帧处理）。
 * @details    寄存器按 ESC 偏移分派（身份/站地址/AL/错误计数器/看门狗/EEPROM/
 *             FMMU/SM/DC），DPRAM 按物理地址 0x1000 起换算成数组下标。帧处理
 *             与 XEtherCATVirtualSlave_exchange 同款：逐数据报判定寻址、读写、
 *             累加 WKC、交换应答 MAC；多节点缓冲复用约定也与虚拟网段一致。
 */
#include "XEtherCATSlaveSoftwareEsc.h"
#include "XEtherCATFrame.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* 编译期容量断言：寄存器区必须覆盖 0x0000~0x09FF（DC 区在 0x0900）；
 * DPRAM 必须覆盖演示布局的输入字节 0x1181（下标 0x181）。
 * 用负数组长度（C99 两家编译器都生效，见 AGENTS 的栈数组教训）。 */
typedef char xethercatSlaveSoftEscRegFits[(XETHERCAT_SLAVE_REG_BYTES >= 0x0A00u) ? 1 : -1];
typedef char xethercatSlaveSoftEscDpramFits[(XETHERCAT_SLAVE_DPRAM_BYTES >= 0x0182u) ? 1 : -1];

/* ==================== 小工具 ==================== */

/** @brief 读 64 位小端（DC 系统时间/偏移用）。 */
static uint64_t xethercatSlaveSoftEscReadU64(const uint8_t* p)
{
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/** @brief 取 64 位值的某个字节（小端）。 */
static uint8_t xethercatSlaveSoftEscU64Byte(uint64_t v, uint32_t k)
{
    return (uint8_t)((v >> (8u * (k & 7u))) & 0xFFu);
}

/**
 * @brief 取一个 SM 的 DPRAM 窗口（物理起始/长度）。
 * @return 配置有效 true（激活位 bit0 置位、起始 ≥ 0x1000、窗口落在 DPRAM 内）。
 */
static bool xethercatSlaveSoftEscSmWindow(const XEtherCATSlaveSoftwareEsc* self, uint32_t n,
                                          uint16_t* start, uint16_t* len)
{
    uint32_t base;
    uint16_t s;
    uint16_t l;

    if (!self || n >= (uint32_t)XETHERCAT_SLAVE_SM_COUNT) return false;
    base = 0x0800u + n * 8u;
    /* SM 激活位：0x0800+8n 块偏移 6 的 bit0。 */
    if ((self->m_regs[base + 6u] & 0x01u) == 0u) return false;
    s = XEtherCAT_readU16(&self->m_regs[base + 0u]);
    l = XEtherCAT_readU16(&self->m_regs[base + 2u]);
    if (s < 0x1000u || l == 0u) return false;
    if ((uint32_t)(s - 0x1000u) + (uint32_t)l > (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES)
        return false;
    if (start) *start = s;
    if (len) *len = l;
    return true;
}

/* ==================== DPRAM 访问（含邮箱状态维护） ==================== */

/**
 * @brief 读一个 DPRAM 字节；读走 SM1 窗口起始地址时清 SM1 状态 bit3。
 * @note  越界（物理地址 < 0x1000 或超出 DPRAM）读回 0，不越界访问数组。
 */
static uint8_t xethercatSlaveSoftEscDpramReadByte(XEtherCATSlaveSoftwareEsc* self,
                                                  uint32_t physical)
{
    uint32_t index;
    uint16_t start;
    uint16_t len;

    if (!self || physical < 0x1000u) return 0u;
    index = physical - 0x1000u;
    if (index >= (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES) return 0u;
    /* 读走 SM1 邮箱：清“邮箱满”位（S11 的应答被主站取走）。 */
    if (xethercatSlaveSoftEscSmWindow(self, 1u, &start, &len) &&
        physical == (uint32_t)start) {
        self->m_regs[0x080Du] =
            (uint8_t)(self->m_regs[0x080Du] & (uint8_t)~XETHERCAT_SM_STATUS_MAILBOX_FULL);
    }
    return self->m_dpram[index];
}

/**
 * @brief 写一个 DPRAM 字节。
 * @note  越界（物理地址 < 0x1000 或超出 DPRAM）静默丢弃，不越界访问数组。
 *        邮箱 pending 的置位在事务级（xethercatSlaveSoftEscWriteReg）完成：
 *        只有从 SM0 起始地址起覆盖满邮箱头的一次写事务才算收到一帧。
 */
static void xethercatSlaveSoftEscDpramWriteByte(XEtherCATSlaveSoftwareEsc* self,
                                                uint32_t physical, uint8_t value)
{
    uint32_t index;

    if (!self || physical < 0x1000u) return;
    index = physical - 0x1000u;
    if (index >= (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES) return;
    self->m_dpram[index] = value;
}

/**
 * @brief 事务级过程数据观测：读/写与激活的 SM2/SM3 窗口重叠就置标志。
 * @note  AL 状态机的 SAFEOP→OP 门槛用（“过程数据至少见过一帧”）。
 */
static void xethercatSlaveSoftEscNoteProcessData(XEtherCATSlaveSoftwareEsc* self,
                                                 uint32_t addr, uint32_t len)
{
    uint16_t start = 0u;
    uint16_t wlen = 0u;

    if (!self || len == 0u) return;
    if (xethercatSlaveSoftEscSmWindow(self, 2u, &start, &wlen) &&
        addr < (uint32_t)start + (uint32_t)wlen &&
        addr + len > (uint32_t)start) {
        self->m_processDataSeen = 1u;
        return;
    }
    if (xethercatSlaveSoftEscSmWindow(self, 3u, &start, &wlen) &&
        addr < (uint32_t)start + (uint32_t)wlen &&
        addr + len > (uint32_t)start) {
        self->m_processDataSeen = 1u;
    }
}

/* ==================== 寄存器逐字节读 ==================== */

/** @brief 读一个寄存器/DPRAM 字节（ESC 偏移语义；越界读回 0）。 */
static uint8_t xethercatSlaveSoftEscRegByte(XEtherCATSlaveSoftwareEsc* self, uint32_t addr)
{
    if (!self) return 0u;
    if (addr >= 0x1000u) return xethercatSlaveSoftEscDpramReadByte(self, addr);
    if (addr >= (uint32_t)XETHERCAT_SLAVE_REG_BYTES) return 0u;
    /* ---- 0x0000~0x0003 类型/版本/构建号（镜像原样） ---- */
    if (addr <= 0x0003u) return self->m_regs[addr];
    /* ---- 0x0008 特性：bit2 = 支持分布式时钟 ---- */
    if (addr == 0x0008u || addr == 0x0009u) {
        uint16_t features = XEtherCATSlaveDc_capable(&self->m_dc)
                                ? (uint16_t)XETHERCAT_FEATURE_DC : 0u;
        return (addr == 0x0008u) ? (uint8_t)(features & 0xFFu)
                                 : (uint8_t)((features >> 8u) & 0xFFu);
    }
    /* ---- AL 控制/状态/状态码 ---- */
    if (addr == 0x0120u) return (uint8_t)(self->m_alControl & 0xFFu);
    if (addr == 0x0121u) return (uint8_t)((self->m_alControl >> 8u) & 0xFFu);
    if (addr == 0x0130u) return (uint8_t)(self->m_alStatus & 0xFFu);
    if (addr == 0x0131u) return (uint8_t)((self->m_alStatus >> 8u) & 0xFFu);
    if (addr == 0x0134u) return (uint8_t)(self->m_alStatusCode & 0xFFu);
    if (addr == 0x0135u) return (uint8_t)((self->m_alStatusCode >> 8u) & 0xFFu);
    /* ---- EEPROM 配置/状态/地址/数据（引擎单源） ---- */
    {
        uint8_t b = 0u;
        if (XEtherCATSlaveEeprom_readByte(&self->m_eeprom, addr, &b)) return b;
    }
    /* ---- DC 区（0x0900~0x09FF，引擎单源；0x092C/0x092D~0x092F/0x09A8 以上
     *      不归引擎——按镜像原样读，与历史口径一致） ---- */
    if (addr >= 0x0900u && addr < 0x0A00u) {
        uint8_t b = 0u;
        if (XEtherCATSlaveDc_readByte(&self->m_dc, addr, &b)) return b;
    }
    /* 其余（含 0x0300~0x0313 错误计数器、0x0410/0x0420 看门狗、0x0600 FMMU、
     * 0x0800 SM、0x0A00 保留区）按镜像原样读；保留区返回 0。 */
    return self->m_regs[addr];
}

/* ==================== 寄存器事务级读 ==================== */

static bool xethercatSlaveSoftEscReadReg(XEtherCATSlaveSoftwareEsc* self, uint16_t addr,
                                         uint8_t* data, uint32_t len)
{
    uint32_t i;

    if (!self || !data || len == 0u) return false;
    /* EEPROM 状态读一次只推进一次（读 0x0502/0x0503 含在本次范围里）。 */
    XEtherCATSlaveEeprom_onReadTx(&self->m_eeprom, addr, (uint16_t)len);
    for (i = 0u; i < len; ++i)
        data[i] = xethercatSlaveSoftEscRegByte(self, (uint32_t)addr + i);
    /* 读过程数据窗口也算“见过过程数据”（只有输入的过程数据站靠这条）。 */
    if ((uint32_t)addr >= 0x1000u)
        xethercatSlaveSoftEscNoteProcessData(self, (uint32_t)addr, len);
    return true;
}

/* ==================== 寄存器事务级写 ==================== */

static bool xethercatSlaveSoftEscWriteReg(XEtherCATSlaveSoftwareEsc* self, uint16_t addr,
                                          const uint8_t* data, uint32_t len)
{
    uint32_t i;

    if (!self || !data || len == 0u) return false;

    /* EEPROM 命令（0x0502 起 2/6 字节）与 DC 事务副作用（0x0900 锁存、
     * 0x0910 稳态、0x0920 偏移、0x0928/0x0930/0x0934/0x0980/0x0981/0x0990/
     * 0x09A0/0x09A4 字段）都收口在共享引擎里。 */
    XEtherCATSlaveEeprom_onWriteTx(&self->m_eeprom, addr, data, (uint16_t)len);
    if ((uint32_t)addr <= 0x0900u && (uint32_t)addr + len > 0x0900u)
        XEtherCATSlaveDc_latch(&self->m_dc, NULL);   /* single-node: ports = raw low 32. */
    XEtherCATSlaveDc_onWriteTx(&self->m_dc, addr, data, (uint16_t)len);

    for (i = 0u; i < len; ++i) {
        uint32_t a = (uint32_t)addr + i;
        if (a >= 0x1000u) {
            xethercatSlaveSoftEscDpramWriteByte(self, a, data[i]);
            continue;
        }
        if (a >= (uint32_t)XETHERCAT_SLAVE_REG_BYTES) continue; /* 0x0A00 以上保留 */
        /* 错误计数器：写任意值把覆盖到的计数器清零（真机口径）。 */
        if (a >= 0x0300u && a < 0x0314u) {
            self->m_regs[a] = 0u;
            continue;
        }
        if (a == 0x0120u) {
            self->m_alControl = (uint16_t)((self->m_alControl & 0xFF00u) | data[i]);
            continue;
        }
        if (a == 0x0121u) {
            self->m_alControl = (uint16_t)((self->m_alControl & 0x00FFu) |
                                           ((uint16_t)data[i] << 8u));
            continue;
        }
        if (a == 0x0130u || a == 0x0131u || a == 0x0134u || a == 0x0135u)
            continue; /* AL 状态/状态码只读（S11 用 setAlStatus 改） */
        if (XEtherCATSlaveEeprom_writeByte(&self->m_eeprom, (uint16_t)a, data[i]))
            continue;
        if (a >= 0x0900u && a < 0x0A00u &&
            XEtherCATSlaveDc_writeByte(&self->m_dc, (uint16_t)a, data[i]))
            continue; /* 计算值区接受写但忽略；0x092C/0x092D~0x092F/0x09A8 以上回镜像。 */
        self->m_regs[a] = data[i];
    }
    /* 事务级邮箱事件：从 SM0 起始地址起覆盖满邮箱头才置 pending/满位
     * （只写头里的一个字节不算收到一帧；主站整帧一次写下时命中）。 */
    {
        uint16_t sm0Start = 0u;
        uint16_t sm0Len = 0u;
        if (xethercatSlaveSoftEscSmWindow(self, 0u, &sm0Start, &sm0Len) &&
            (uint32_t)addr <= (uint32_t)sm0Start &&
            (uint32_t)addr + len >=
                (uint32_t)sm0Start + (uint32_t)XETHERCAT_MBX_HEADER_LEN) {
            self->m_mailboxPending = 1u;
            self->m_regs[0x0805u] =
                (uint8_t)(self->m_regs[0x0805u] | XETHERCAT_SM_STATUS_MAILBOX_FULL);
        }
    }
    if ((uint32_t)addr >= 0x1000u)
        xethercatSlaveSoftEscNoteProcessData(self, (uint32_t)addr, len);
    return true;
}

/* ==================== 逻辑地址过程数据（FMMU） ==================== */

static uint16_t xethercatSlaveSoftEscLogical(XEtherCATSlaveSoftwareEsc* self, uint8_t command,
                                             uint32_t logical, uint8_t* data, uint16_t len)
{
    bool isRead = (command == (uint8_t)XEtherCATCommand_LRD ||
                   command == (uint8_t)XEtherCATCommand_LRW);
    bool isWrite = (command == (uint8_t)XEtherCATCommand_LWR ||
                    command == (uint8_t)XEtherCATCommand_LRW);
    bool didRead = false;
    bool didWrite = false;
    uint16_t i;
    uint32_t f;

    if (!self || !data) return 0u;
    for (i = 0u; i < len; ++i) {
        uint32_t la = logical + (uint32_t)i;
        for (f = 0u; f < (uint32_t)XETHERCAT_SLAVE_FMMU_COUNT; ++f) {
            uint32_t base = 0x0600u + f * 16u;
            const uint8_t* fm = &self->m_regs[base];
            uint32_t logStart;
            uint16_t logLen;
            uint16_t physStart;
            uint8_t type;

            if ((fm[12] & 0x01u) == 0u) continue; /* FMMU 激活位 bit0 */
            logStart = XEtherCAT_readU32(fm + 0u);
            logLen = XEtherCAT_readU16(fm + 4u);
            physStart = XEtherCAT_readU16(fm + 8u);
            type = fm[11];
            if (logLen == 0u || la < logStart || la >= logStart + (uint32_t)logLen)
                continue;
            if (type == 2u && isWrite) {
                uint32_t phys = (uint32_t)physStart + (la - logStart);
                xethercatSlaveSoftEscDpramWriteByte(self, phys, data[i]);
                didWrite = true;
            } else if (type == 1u && isRead) {
                uint32_t phys = (uint32_t)physStart + (la - logStart);
                data[i] = xethercatSlaveSoftEscDpramReadByte(self, phys);
                didRead = true;
            }
        }
    }
    /* WKC 口径与 XEtherCATVirtualSlave_exchange 一致：读 +1；LRW 写 +2、
     * 纯写（LWR）+1。 */
    if (didRead || didWrite) self->m_processDataSeen = 1u;
    /* 输出事件：命中输出 FMMU 的写事务 +1（协议层 run 比对计数后做 OD
     * 映射/输出回调/看门狗重置——软件 ESC 自己不认识对象字典）。 */
    if (didWrite) ++self->m_outputEvents;
    return (uint16_t)((didRead ? 1u : 0u) |
                      (didWrite ? (command == (uint8_t)XEtherCATCommand_LRW ? 2u : 1u)
                                : 0u));
}

/* ==================== 帧处理 ==================== */

uint32_t XEtherCATSlaveSoftwareEsc_exchange(void* user, const uint8_t* frame, uint32_t len,
                                            uint8_t* response, uint32_t cap)
{
    XEtherCATSlaveSoftwareEsc* self = (XEtherCATSlaveSoftwareEsc*)user;
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint8_t requestSrc[6];

    if (!self || !frame || !response || cap < len ||
        len < XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN ||
        len > XETHERCAT_MAX_FRAME_LEN ||
        !XEtherCATFrame_isEtherCAT(frame, len))
        return 0u;

    /* 网段会把上一台处理后的同一缓冲再传进来（response == frame），
     * 自拷贝跳过；请求源 MAC 先记下来再写应答头。 */
    memcpy(requestSrc, frame + 6u, 6u);
    if (response != frame)
        memcpy(response, frame, len);
    memcpy(response + 0u, requestSrc, 6u);
    memcpy(response + 6u, self->m_mac, 6u);

    if (!XEtherCATFrameParser_init(&parser, response, len))
        return 0u;

    while (XEtherCATFrameParser_next(&parser, &dg)) {
        uint8_t* data = (uint8_t*)dg.m_data;
        uint16_t wkc = XEtherCAT_readU16(data + dg.m_dataLen);
        uint16_t add = 0u;
        bool match = false;
        uint16_t station = 0u;

        switch (dg.m_command) {
        case (uint8_t)XEtherCATCommand_APRD:
        case (uint8_t)XEtherCATCommand_APWR:
        case (uint8_t)XEtherCATCommand_APRW:
            /* 自增地址：网段逐跳把 ADP 加 1，第 position 台收到 0 才被寻址。 */
            match = (dg.m_adp == 0u);
            break;
        case (uint8_t)XEtherCATCommand_FPRD:
        case (uint8_t)XEtherCATCommand_FPWR:
        case (uint8_t)XEtherCATCommand_FPRW:
            station = XEtherCAT_readU16(self->m_regs + 0x0010u);
            match = (station != 0u && dg.m_adp == station);
            break;
        case (uint8_t)XEtherCATCommand_BRD:
        case (uint8_t)XEtherCATCommand_BWR:
        case (uint8_t)XEtherCATCommand_BRW:
            match = true; /* 广播：全线上每台都参与（WKC 逐台累加）。 */
            break;
        case (uint8_t)XEtherCATCommand_LRD:
        case (uint8_t)XEtherCATCommand_LWR:
        case (uint8_t)XEtherCATCommand_LRW:
            match = true; /* FMMU 映射命中多少字节由 xethercatSlaveSoftEscLogical 决定。 */
            break;
        case (uint8_t)XEtherCATCommand_ARMW:
        case (uint8_t)XEtherCATCommand_FRMW:
            /* 读多写命令只由支持 DC 的从站参与（不支持的不读不写不计 WKC）。 */
            match = XEtherCATSlaveDc_capable(&self->m_dc);
            break;
        default:
            break;
        }

        if (match) {
            if (dg.m_command == (uint8_t)XEtherCATCommand_LRD ||
                dg.m_command == (uint8_t)XEtherCATCommand_LWR ||
                dg.m_command == (uint8_t)XEtherCATCommand_LRW) {
                add = xethercatSlaveSoftEscLogical(self, dg.m_command,
                                                   ((uint32_t)dg.m_ado << 16) | dg.m_adp,
                                                   data, dg.m_dataLen);
            } else if (dg.m_command == (uint8_t)XEtherCATCommand_ARMW) {
                /* 自增地址读多写：到达值 0 的这台读 ADO，其余从站写同一 ADO。 */
                if (dg.m_adp == 0u) {
                    if (xethercatSlaveSoftEscReadReg(self, dg.m_ado, data, dg.m_dataLen))
                        add = 1u;
                } else if (xethercatSlaveSoftEscWriteReg(self, dg.m_ado, data, dg.m_dataLen)) {
                    add = 1u;
                }
            } else if (dg.m_command == (uint8_t)XEtherCATCommand_FRMW) {
                /* 配置地址读多写：ADP == 本站站地址的这台读，其余支持 DC 的台写。 */
                station = XEtherCAT_readU16(self->m_regs + 0x0010u);
                if (station != 0u && dg.m_adp == station) {
                    if (xethercatSlaveSoftEscReadReg(self, dg.m_ado, data, dg.m_dataLen))
                        add = 1u;
                } else if (xethercatSlaveSoftEscWriteReg(self, dg.m_ado, data, dg.m_dataLen)) {
                    add = 1u;
                }
            } else {
                bool isRead = dg.m_command == (uint8_t)XEtherCATCommand_APRD ||
                              dg.m_command == (uint8_t)XEtherCATCommand_FPRD ||
                              dg.m_command == (uint8_t)XEtherCATCommand_BRD;
                bool isWrite = dg.m_command == (uint8_t)XEtherCATCommand_APWR ||
                               dg.m_command == (uint8_t)XEtherCATCommand_FPWR ||
                               dg.m_command == (uint8_t)XEtherCATCommand_BWR;
                bool isBoth = dg.m_command == (uint8_t)XEtherCATCommand_APRW ||
                              dg.m_command == (uint8_t)XEtherCATCommand_FPRW ||
                              dg.m_command == (uint8_t)XEtherCATCommand_BRW;
                if (isRead || isBoth) {
                    if (xethercatSlaveSoftEscReadReg(self, dg.m_ado, data, dg.m_dataLen))
                        add = (uint16_t)(add | 1u);
                }
                if (isWrite || isBoth) {
                    if (xethercatSlaveSoftEscWriteReg(self, dg.m_ado, data, dg.m_dataLen)) {
                        /* 纯写 +1；读写命令的写部分 +2（与主站期望值同口径）。 */
                        add = (uint16_t)(add | (isBoth ? 2u : 1u));
                    }
                }
            }
        }
        /* 回填 WKC：同一帧里前面的从站已写过自己的贡献，这里累加。 */
        XEtherCAT_writeU16(data + dg.m_dataLen, (uint16_t)(wkc + add));
        self->m_wkc += (uint64_t)add;
    }
    ++self->m_framesProcessed;
    return len;
}

/* ==================== ESC 访问抽象后端 ==================== */

static bool xethercatSlaveSoftEscApiRead(void* ctx, uint16_t addr, uint8_t* data,
                                         uint32_t len)
{
    return xethercatSlaveSoftEscReadReg((XEtherCATSlaveSoftwareEsc*)ctx, addr, data, len);
}

static bool xethercatSlaveSoftEscApiWrite(void* ctx, uint16_t addr, const uint8_t* data,
                                          uint32_t len)
{
    return xethercatSlaveSoftEscWriteReg((XEtherCATSlaveSoftwareEsc*)ctx, addr, data, len);
}

bool XEtherCATSlaveSoftwareEsc_bindEsc(XEtherCATSlaveSoftwareEsc* esc, XEtherCATSlaveEsc* out)
{
    static const XEtherCATSlaveEscOps kOps = {
        xethercatSlaveSoftEscApiRead,
        xethercatSlaveSoftEscApiWrite
    };
    if (!esc || !out) return false;
    return XEtherCATSlaveEsc_init(out, &kOps, esc);
}

/* ==================== 构造/配置 ==================== */

void XEtherCATSlaveSoftwareEsc_init(XEtherCATSlaveSoftwareEsc* esc)
{
    if (!esc) return;
    memset(esc, 0, sizeof(*esc));
    XEtherCATSlaveDc_init(&esc->m_dc);
    XEtherCATSlaveDc_setCapable(&esc->m_dc, true);   /* 0x0008 bit2 = DC（可关）。 */
    XEtherCATSlaveEeprom_init(&esc->m_eeprom, esc->m_sii, XETHERCAT_SLAVE_SII_WORDS);
    /* 缺省 MAC 02:00:00:00:00:02（与 XEtherCATVirtualSlave 缺省一致）。 */
    esc->m_mac[0] = 0x02u;
    esc->m_mac[5] = 0x02u;
    /* 0x0000 类型 = 0x08（ET1100/ZS-DIO 夹具口径）；0x0001 版本 = 1。 */
    esc->m_regs[0x0000u] = 0x08u;
    esc->m_regs[0x0001u] = 0x01u;
    /* 0x0004 FMMU 数 / 0x0005 SM 数 / 0x0006 RAM 大小（KB）。 */
    esc->m_regs[0x0004u] = (uint8_t)XETHERCAT_SLAVE_FMMU_COUNT;
    esc->m_regs[0x0005u] = (uint8_t)XETHERCAT_SLAVE_SM_COUNT;
    XEtherCAT_writeU16(&esc->m_regs[0x0006u], 8u);
    /* 0x0008 特性：bit2 = 支持分布式时钟。 */
    esc->m_regs[0x0008u] = (uint8_t)(XETHERCAT_FEATURE_DC & 0xFFu);
    esc->m_regs[0x0009u] = (uint8_t)((XETHERCAT_FEATURE_DC >> 8u) & 0xFFu);
    /* 0x0110 数据链路状态：端口 0/1 链路都通（单节点仿真）。 */
    esc->m_regs[0x0110u] = 0x03u;
    esc->m_alStatus = (uint16_t)XEtherCATState_Init;
    esc->m_alStatusCode = 0u;
    /* 缺省 ZS-DIO 演示对象字典；0x6000/0x7000 变量别名到 DPRAM 的 SM3/SM2 窗口。 */
    (void)XEtherCATSlaveOd_defaultDio(
        &esc->m_odState,
        &esc->m_dpram[XETHERCAT_SLAVE_DEMO_INPUT_ADDR - 0x1000u],
        &esc->m_dpram[XETHERCAT_SLAVE_DEMO_OUTPUT_ADDR - 0x1000u]);
}

void XEtherCATSlaveSoftwareEsc_setMac(XEtherCATSlaveSoftwareEsc* esc, const uint8_t mac[6])
{
    if (!esc || !mac) return;
    memcpy(esc->m_mac, mac, 6u);
}

const uint8_t* XEtherCATSlaveSoftwareEsc_mac(const XEtherCATSlaveSoftwareEsc* esc)
{
    return esc ? esc->m_mac : NULL;
}

uint16_t XEtherCATSlaveSoftwareEsc_stationAddress(const XEtherCATSlaveSoftwareEsc* esc)
{
    if (!esc) return 0u;
    return XEtherCAT_readU16(&esc->m_regs[0x0010u]);
}

void XEtherCATSlaveSoftwareEsc_setAlStatus(XEtherCATSlaveSoftwareEsc* esc, uint16_t status,
                                           uint16_t statusCode)
{
    if (!esc) return;
    esc->m_alStatus = status;
    esc->m_alStatusCode = statusCode;
}

bool XEtherCATSlaveSoftwareEsc_mailboxPending(const XEtherCATSlaveSoftwareEsc* esc)
{
    return esc != NULL && esc->m_mailboxPending != 0u;
}

void XEtherCATSlaveSoftwareEsc_clearMailboxPending(XEtherCATSlaveSoftwareEsc* esc)
{
    if (!esc) return;
    esc->m_mailboxPending = 0u;
    esc->m_regs[0x0805u] =
        (uint8_t)(esc->m_regs[0x0805u] & (uint8_t)~XETHERCAT_SM_STATUS_MAILBOX_FULL);
}

void XEtherCATSlaveSoftwareEsc_setMailboxInFull(XEtherCATSlaveSoftwareEsc* esc, bool full)
{
    if (!esc) return;
    if (full)
        esc->m_regs[0x080Du] =
            (uint8_t)(esc->m_regs[0x080Du] | XETHERCAT_SM_STATUS_MAILBOX_FULL);
    else
        esc->m_regs[0x080Du] =
            (uint8_t)(esc->m_regs[0x080Du] & (uint8_t)~XETHERCAT_SM_STATUS_MAILBOX_FULL);
}

/* ==================== 测试钩子 ==================== */

void XEtherCATSlaveSoftwareEsc_setSiiImage(XEtherCATSlaveSoftwareEsc* esc,
                                           const uint16_t* words, uint32_t wordCount)
{
    if (!esc) return;
    memset(esc->m_sii, 0, sizeof(esc->m_sii));
    if (!words) return;
    if (wordCount > (uint32_t)XETHERCAT_SLAVE_SII_WORDS)
        wordCount = (uint32_t)XETHERCAT_SLAVE_SII_WORDS;
    memcpy(esc->m_sii, words, (size_t)wordCount * sizeof(uint16_t));
}

void XEtherCATSlaveSoftwareEsc_setEepromBusyReads(XEtherCATSlaveSoftwareEsc* esc, uint32_t n)
{
    if (!esc) return;
    XEtherCATSlaveEeprom_setBusyReads(&esc->m_eeprom, n);
}

void XEtherCATSlaveSoftwareEsc_setEepromNackLeft(XEtherCATSlaveSoftwareEsc* esc, uint32_t n)
{
    if (!esc) return;
    XEtherCATSlaveEeprom_setNackLeft(&esc->m_eeprom, n);
}

void XEtherCATSlaveSoftwareEsc_setEepromR64(XEtherCATSlaveSoftwareEsc* esc, bool r64)
{
    if (!esc) return;
    XEtherCATSlaveEeprom_setR64(&esc->m_eeprom, r64);
}

void XEtherCATSlaveSoftwareEsc_setDcCapable(XEtherCATSlaveSoftwareEsc* esc, bool capable)
{
    if (!esc) return;
    XEtherCATSlaveDc_setCapable(&esc->m_dc, capable);
    if (capable) {
        esc->m_regs[0x0008u] =
            (uint8_t)(esc->m_regs[0x0008u] | (XETHERCAT_FEATURE_DC & 0xFFu));
        esc->m_regs[0x0009u] =
            (uint8_t)(esc->m_regs[0x0009u] | ((XETHERCAT_FEATURE_DC >> 8u) & 0xFFu));
    } else {
        esc->m_regs[0x0008u] =
            (uint8_t)(esc->m_regs[0x0008u] & (uint8_t)~(XETHERCAT_FEATURE_DC & 0xFFu));
        esc->m_regs[0x0009u] =
            (uint8_t)(esc->m_regs[0x0009u] &
                      (uint8_t)~((XETHERCAT_FEATURE_DC >> 8u) & 0xFFu));
    }
}

void XEtherCATSlaveSoftwareEsc_setLocalTime(XEtherCATSlaveSoftwareEsc* esc, uint64_t ns)
{
    if (esc) XEtherCATSlaveDc_setRawNs(&esc->m_dc, ns);
}

uint64_t XEtherCATSlaveSoftwareEsc_localTimeNs(const XEtherCATSlaveSoftwareEsc* esc)
{
    return esc ? XEtherCATSlaveDc_rawNs(&esc->m_dc) : 0u;
}

const XEtherCATSlaveDc* XEtherCATSlaveSoftwareEsc_dc(const XEtherCATSlaveSoftwareEsc* esc)
{
    return esc ? &esc->m_dc : NULL;
}

uint64_t XEtherCATSlaveSoftwareEsc_outputEvents(const XEtherCATSlaveSoftwareEsc* esc)
{
    return esc ? esc->m_outputEvents : 0u;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
