// FingerProtocol.cpp : 指纹模块协议实现
#include "pch.h"
#include "framework.h"
#include "FingerProtocol.h"

CFingerProtocol::CFingerProtocol()
    : m_pPort(nullptr)
    , m_dwAddress(0xFFFFFFFF)
{
}

CFingerProtocol::~CFingerProtocol()
{
}

// ---------------------------------------------------------------------------
// 组帧并发送
//
// 一帧的完整布局：
//   [0..1]   包头 EF 01
//   [2..5]   地址 4 字节（高字节在前）
//   [6]      包标识 01（命令）
//   [7..8]   包长度 2 字节（高字节在前）
//   [9]      指令码
//   [10..]   参数
//   末 2 字节 校验和
//
// 包长度 = 指令码(1) + 参数(n) + 校验和(2) = n + 3
// ---------------------------------------------------------------------------
bool CFingerProtocol::SendPacket(BYTE bFlag, const BYTE* pParams, int nParamLen,
                                 BYTE bCmd, bool bHasCmd)
{
    if (m_pPort == nullptr || !m_pPort->IsOpen())
        return false;

    const int nContent = (bHasCmd ? 1 : 0) + nParamLen;   // 指令码 + 参数
    const int nPacketLen = nContent + 2;                  // 再加校验和 2 字节
    const int nTotal = 9 + nContent + 2;

    BYTE buf[512];
    if (nTotal > static_cast<int>(sizeof(buf)))
        return false;

    int i = 0;
    buf[i++] = 0xEF;                                    // 包头
    buf[i++] = 0x01;
    buf[i++] = static_cast<BYTE>((m_dwAddress >> 24) & 0xFF);   // 地址，高字节在前
    buf[i++] = static_cast<BYTE>((m_dwAddress >> 16) & 0xFF);
    buf[i++] = static_cast<BYTE>((m_dwAddress >> 8)  & 0xFF);
    buf[i++] = static_cast<BYTE>( m_dwAddress        & 0xFF);
    buf[i++] = bFlag;                                   // 包标识
    buf[i++] = static_cast<BYTE>((nPacketLen >> 8) & 0xFF);     // 包长度，高字节在前
    buf[i++] = static_cast<BYTE>( nPacketLen       & 0xFF);

    if (bHasCmd)
        buf[i++] = bCmd;
    for (int k = 0; k < nParamLen; ++k)
        buf[i++] = pParams[k];

    // 校验和从包标识（下标 6）开始，累加到末字节之前
    WORD sum = 0;
    for (int k = 6; k < i; ++k)
        sum = static_cast<WORD>(sum + buf[k]);

    buf[i++] = static_cast<BYTE>((sum >> 8) & 0xFF);    // 校验和，高字节在前
    buf[i++] = static_cast<BYTE>( sum       & 0xFF);

    m_pPort->Purge();                                   // 发之前先清干净
    const int nSent = m_pPort->Write(buf, i);
    return nSent == i;
}

// ---------------------------------------------------------------------------
// 读入指定长度
//
// 串口是流式的，一次 ReadFile 未必读满，所以要循环累积。
// 整个读取过程有个总超时，避免死等。
// ---------------------------------------------------------------------------
bool CFingerProtocol::ReadExact(BYTE* pBuffer, int nWant, DWORD dwTimeoutMs)
{
    if (m_pPort == nullptr || !m_pPort->IsOpen())
        return false;

    const DWORD dwStart = ::GetTickCount();
    int nGot = 0;

    while (nGot < nWant)
    {
        if (::GetTickCount() - dwStart > dwTimeoutMs)
            break;                                      // 超时，返回已读到的

        const int nRet = m_pPort->Read(pBuffer + nGot, nWant - nGot, 500);
        if (nRet < 0)
            return false;                               // 读出错
        nGot += nRet;
    }
    return nGot >= nWant;
}

// ---------------------------------------------------------------------------
// 接收应答包
//
// 应答包格式：
//   [0..1] 包头 EF 01
//   [2..5] 地址
//   [6]    包标识（应答是 0x07，数据包是 0x02，结束包是 0x08）
//   [7..8] 包长度
//   [9]    确认码
//   [10..] 附加数据
//   末 2 字节 校验和
//
// 返回值：确认码（0 成功），-1 通信失败
// ---------------------------------------------------------------------------
int CFingerProtocol::RecvAck(BYTE* pExtra, int nExtraMax, int* pExtraLen,
                             DWORD dwTimeoutMs)
{
    if (pExtraLen != nullptr)
        *pExtraLen = 0;

    // 按"9 字节包头 + 包长度字节包体"读，和 UpImage 保持一致。
    // 应答包包体第 1 个字节是确认码，剩下的是附加数据，末尾 2 字节校验和。
    BYTE hdr[9];
    if (!ReadExact(hdr, sizeof(hdr), dwTimeoutMs))
        return -1;

    // 包头校验：不是 EF 01 说明同步错了
    if (hdr[0] != 0xEF || hdr[1] != 0x01)
        return -1;

    const WORD wPacketLen = static_cast<WORD>((hdr[7] << 8) | hdr[8]);
    if (wPacketLen < 3 || wPacketLen > 1024)
        return -1;

    BYTE body[1024];
    if (!ReadExact(body, wPacketLen, dwTimeoutMs))
        return -1;

    const BYTE bConfirm = body[0];

    // 校验和：从包标识(hdr[6]) 累加到包体末尾之前
    WORD sum = 0;
    for (int k = 6; k < 9; ++k)
        sum = static_cast<WORD>(sum + hdr[k]);

    const int nExtra = static_cast<int>(wPacketLen) - 3;   // 确认码1 + 校验和2
    for (int k = 0; k < nExtra + 1; ++k)                   // 含确认码本身
        sum = static_cast<WORD>(sum + body[k]);

    const WORD wRecvSum = static_cast<WORD>((body[nExtra + 1] << 8) | body[nExtra + 2]);
    if (sum != wRecvSum)
        return -1;                           // 校验失败，整个包作废

    if (pExtra != nullptr && nExtraMax > 0 && nExtra > 0)
    {
        const int nCopy = (nExtra < nExtraMax) ? nExtra : nExtraMax;
        ::CopyMemory(pExtra, body + 1, nCopy);
        if (pExtraLen != nullptr)
            *pExtraLen = nExtra;
    }

    return bConfirm;
}

// ---------------------------------------------------------------------------
// 0x13 验证密码
//
// 上电后第一条指令。密码默认 0x00000000。
// 模块回 0x00 说明握手成功，说明"设备真的在"。
// ---------------------------------------------------------------------------
int CFingerProtocol::VerifyPassword()
{
    const BYTE pwd[4] = { 0x00, 0x00, 0x00, 0x00 };
    if (!SendPacket(0x01, pwd, 4, FP_CMD_VERIFY_PWD, true))
        return -1;
    return RecvAck(nullptr, 0, nullptr, 2000);
}

// ---------------------------------------------------------------------------
// 0x0F 读系统参数
//
// 返回 16 字节参数表，按 word 偏移解释：
//   word 0  状态寄存器
//   word 1  传感器类型
//   word 2  指纹库容量      <- 作业里的 300
//   word 3  安全等级 1~5    <- 作业里的 3
//   word 4-5 设备地址（32 位，占两个 word）
//   word 6  包大小代码 0/1/2/3 -> 32/64/128/256
//   word 7  波特率 N，波特率 = 9600*N   <- 115200 就是 N=12
// ---------------------------------------------------------------------------
int CFingerProtocol::ReadSysPara(FpSysPara* pPara)
{
    if (!SendPacket(0x01, nullptr, 0, FP_CMD_READ_SYS_PARA, true))
        return -1;

    BYTE extra[64];
    int  nLen = 0;
    const int nRet = RecvAck(extra, sizeof(extra), &nLen, 3000);
    if (nRet != FP_OK || nLen < 16)
        return (nRet == FP_OK) ? -1 : nRet;

    if (pPara != nullptr)
    {
        // 参数表里每个字段都是 2 字节，高字节在前
        auto word_at = [&](int idx) -> WORD {
            return static_cast<WORD>((extra[idx * 2] << 8) | extra[idx * 2 + 1]);
        };
        pPara->wStatusRegister = word_at(0);
        pPara->wSensorType     = word_at(1);
        pPara->wCapacity       = word_at(2);
        pPara->wSecurityLevel  = word_at(3);
        pPara->dwDeviceAddress = (static_cast<DWORD>(word_at(4)) << 16) | word_at(5);
        pPara->wPacketSizeCode = word_at(6);
        pPara->wBaudRateN      = word_at(7);

        // 顺便把模块地址同步下来，后续指令要用它
        m_dwAddress = pPara->dwDeviceAddress;
    }
    return FP_OK;
}

// ---------------------------------------------------------------------------
// 0x1D 读有效模板数量
// ---------------------------------------------------------------------------
int CFingerProtocol::ReadTemplateNum(WORD* pNum)
{
    if (!SendPacket(0x01, nullptr, 0, FP_CMD_READ_TEMPLATE_NUM, true))
        return -1;

    BYTE extra[8];
    int  nLen = 0;
    const int nRet = RecvAck(extra, sizeof(extra), &nLen, 2000);
    if (nRet != FP_OK)
        return nRet;

    if (pNum != nullptr && nLen >= 2)
        *pNum = static_cast<WORD>((extra[0] << 8) | extra[1]);
    return FP_OK;
}

// ---------------------------------------------------------------------------
// 0x01 采集图像
//
// 这条指令只让模块"拍一张照存到自己内部的图像缓存里"，
// 图片并没有传到电脑。要拿到图必须再发 0x0A。
//
// 常见返回：0x00 成功 / 0x02 没手指 / 0x03 图像太差
// ---------------------------------------------------------------------------
int CFingerProtocol::GenImage()
{
    if (!SendPacket(0x01, nullptr, 0, FP_CMD_GET_IMAGE, true))
        return -1;
    return RecvAck(nullptr, 0, nullptr, 5000);
}

// ---------------------------------------------------------------------------
// 0x0A 上传图像
//
// 模块把内部缓存的图切成若干包发过来，包结构统一为：
//
//   [0..1]  EF 01          包头
//   [2..5]  地址 4 字节
//   [6]     包标识         0x07=应答  0x02=数据  0x08=结束
//   [7..8]  包长度（高字节在前）
//   [9..]   包体，共"包长度"个字节，其中最后 2 字节是校验和
//
// ★ 关键：包头固定 9 字节，包体长度由包长度字段决定。
//   早先版本按 10 字节读包头（想让应答包多读 1 个确认码），
//   结果每个数据包都多吃 1 个字节，几百包累积后彻底失步，
//   表现为"永远收不到数据、报上传失败"。必须严格按 9+包长度 读。
//
// 包体含义：
//   应答包 0x07：包体 = 确认码(1) + 附加数据 + 校验和(2)
//   数据包 0x02：包体 = 图像数据 + 校验和(2)     ← 没有确认码
//   结束包 0x08：包体 = 校验和(2)
//
// 总数据量：256 x 288 像素，每像素 4bit = 36864 字节。
//
// 返回值：0 成功，否则是错误码。-1 表示串口发送失败。
// pOutLen 回传实际收到的字节数，调用方靠它区分 4bit / 8bit。
// ---------------------------------------------------------------------------
int CFingerProtocol::UpImage(BYTE* pOut, int nOutSize, int* pOutLen)
{
    if (pOutLen != nullptr)
        *pOutLen = 0;

    if (!SendPacket(0x01, nullptr, 0, FP_CMD_UP_IMAGE, true))
        return -1;

    int nTotal = 0;
    int nPktCount = 0;
    CString sDiag;

    auto appendData = [&](const BYTE* p, int n) {
        if (n <= 0 || pOut == nullptr)
            return;
        const int nRoom = nOutSize - nTotal;
        if (nRoom <= 0)
            return;
        const int nCopy = (n < nRoom) ? n : nRoom;
        ::CopyMemory(pOut + nTotal, p, nCopy);
        nTotal += nCopy;
    };

    BYTE hdr[9];            // 包头固定 9 字节
    BYTE body[2048];        // 包体（含末尾 2 字节校验和）
                            // 留大一点：结束包可能携带最后一段图像数据

    // ---- 第一包：应答包 0x07，确认码决定能不能传 ----
    if (!ReadExact(hdr, sizeof(hdr), 8000))
        return FP_ERR_RECV;

    if (hdr[0] != 0xEF || hdr[1] != 0x01)
        return FP_ERR_RECV;

    WORD wLen = static_cast<WORD>((hdr[7] << 8) | hdr[8]);
    if (wLen < 3 || wLen > static_cast<WORD>(sizeof(body)))
        return FP_ERR_RECV;

    if (!ReadExact(body, wLen, 8000))
        return FP_ERR_RECV;

    // 应答包包体第 1 个字节是确认码
    const BYTE bConfirm = body[0];
    if (bConfirm != FP_OK)
        return bConfirm;                     // 例如 0x0F / 0x15

    // 应答包理论上不带图像数据，万一带了也收下
    // 包体 = 确认码(1) + 数据 + 校验和(2)  →  数据长度 = 包长度 - 3
    appendData(body + 1, static_cast<int>(wLen) - 3);

    // ---- 后续：数据包 0x02 连续到达，直到结束包 0x08 ----
    while (true)
    {
        if (!ReadExact(hdr, sizeof(hdr), 8000))
        {
            sDiag.Format(_T("中断：读包头超时，已收 %d 包"), nPktCount);
            break;
        }

        if (hdr[0] != 0xEF || hdr[1] != 0x01)
        {
            sDiag.Format(_T("中断：包头错(%02X %02X)，已收 %d 包"),
                         hdr[0], hdr[1], nPktCount);
            break;
        }

        const BYTE bFlag = hdr[6];
        wLen = static_cast<WORD>((hdr[7] << 8) | hdr[8]);

        // 结束包也带 2 字节校验和，要读掉；包长度异常则终止
        if (wLen > static_cast<WORD>(sizeof(body)))
        {
            sDiag.Format(_T("中断：包长度异常(%u)，已收 %d 包"), wLen, nPktCount);
            break;
        }

        if (!ReadExact(body, wLen, 8000))
        {
            sDiag.Format(_T("中断：读包体超时，已收 %d 包"), nPktCount);
            break;
        }

        if (bFlag == 0x08)                   // 结束包
        {
            // ★ 重要：部分 AS608/AS508 固件会把"最后一段图像数据"
            //   直接塞进结束包的包体里（包标识 0x08，但包长度远大于 2）。
            //   如果只当成"没有数据的结束标志"直接丢掉，
            //   最终就会少收正好一个包的数据 —— 图像最下面会缺两行。
            //   实测本机模块：143 个数据包(36608 字节) + 结束包内 256 字节 = 36864。
            const int nTailData = static_cast<int>(wLen) - 2;
            if (nTailData > 0)
            {
                appendData(body, nTailData);
                sDiag.Format(_T("结束包内还有 %d 字节数据"), nTailData);
            }

            // 结束包之后显式再补读一小会儿：
            // 有些固件的结束包发得比最后一个数据包还早，
            // 最后一个数据包可能还滞留在串口缓冲区里。
            const DWORD dwGrace = ::GetTickCount();
            while (nTotal < nOutSize && (::GetTickCount() - dwGrace) < 300)
            {
                BYTE h2[9];
                if (!ReadExact(h2, sizeof(h2), 150))
                    break;
                if (h2[0] != 0xEF || h2[1] != 0x01)
                    break;
                if (h2[6] != 0x02)
                    break;

                WORD w2 = static_cast<WORD>((h2[7] << 8) | h2[8]);
                if (w2 == 0 || w2 > static_cast<WORD>(sizeof(body)))
                    break;
                if (!ReadExact(body, w2, 300))
                    break;

                appendData(body, static_cast<int>(w2) - 2);
                ++nPktCount;
            }

            if (sDiag.IsEmpty())
                sDiag.Format(_T("正常结束：共 %d 个数据包，%d 字节"), nPktCount, nTotal);
            else
            {
                CString s2;
                s2.Format(_T("%s（数据包 %d 个，合计 %d 字节）"),
                          static_cast<LPCTSTR>(sDiag), nPktCount, nTotal);
                sDiag = s2;
            }
            break;
        }

        if (bFlag != 0x02)                   // 不是数据包，异常
        {
            sDiag.Format(_T("中断：包标识异常(0x%02X)，已收 %d 包"), bFlag, nPktCount);
            break;
        }

        // 数据包包体 = 数据 + 校验和(2)  →  数据长度 = 包长度 - 2
        appendData(body, static_cast<int>(wLen) - 2);
        ++nPktCount;

        if (nTotal >= nOutSize)              // 收满了
        {
            sDiag.Format(_T("缓冲区已满：共 %d 包，%d 字节"), nPktCount, nTotal);
            break;
        }
    }

    m_strLastDiag = sDiag;

    if (pOutLen != nullptr)
        *pOutLen = nTotal;

    return (nTotal > 0) ? FP_OK : FP_ERR_UP_IMAGE_FAIL;
}

// ---------------------------------------------------------------------------
// 确认码翻译
// ---------------------------------------------------------------------------
CString CFingerProtocol::ConfirmText(int nCode)
{
    switch (nCode)
    {
    case FP_OK:                 return _T("OK");
    case -1:                    return _T("通信超时（模块没回应）");
    case FP_ERR_RECV:           return _T("收包有错");
    case FP_ERR_NO_FINGER:      return _T("传感器上没有手指");
    case FP_ERR_IMAGE_FAIL:     return _T("采集图像失败");
    case FP_ERR_IMAGE_TOO_DRY:  return _T("图像太干、太淡");
    case FP_ERR_IMAGE_TOO_WET:  return _T("图像太湿、太糊");
    case FP_ERR_IMAGE_TOO_MESSY:return _T("图像太乱");
    case FP_ERR_IMAGE_TOO_FEW:  return _T("特征点太少");
    case FP_ERR_NOT_MATCH:      return _T("指纹不匹配");
    case FP_ERR_NOT_FOUND:      return _T("没搜索到指纹");
    case FP_ERR_MERGE_FAIL:     return _T("特征合并失败");
    case FP_ERR_BAD_LOCATION:   return _T("指纹库地址越界");
    case FP_ERR_READ_TEMPLATE:  return _T("读模板出错");
    case FP_ERR_UP_CHAR_FAIL:   return _T("上传特征失败");
    case FP_ERR_RECV_LATER:     return _T("模块不能接收后续数据");
    case FP_ERR_UP_IMAGE_FAIL:  return _T("上传图像失败");
    case FP_ERR_DELETE_FAIL:    return _T("删除模板失败");
    case FP_ERR_EMPTY_FAIL:     return _T("清空指纹库失败");
    case FP_ERR_BAD_PASSWORD:   return _T("密码不正确");
    case FP_ERR_NO_VALID_IMAGE: return _T("缓存内无有效图像");
    case FP_ERR_FLASH:          return _T("读写 Flash 出错");
    case FP_ERR_LIB_FULL:       return _T("指纹库已满");
    default:
        {
            CString s;
            s.Format(_T("确认码 0x%02X"), nCode);
            return s;
        }
    }
}

// ---------------------------------------------------------------------------
// 十六进制串，日志里显示收发内容用
// ---------------------------------------------------------------------------
CString CFingerProtocol::HexString(const BYTE* pData, int nLen, int nMaxShow)
{
    CString s;
    if (pData == nullptr || nLen <= 0)
        return s;

    const int nShow = (nLen < nMaxShow) ? nLen : nMaxShow;
    for (int i = 0; i < nShow; ++i)
    {
        CString t;
        t.Format(_T("%02X "), pData[i]);
        s += t;
    }
    if (nLen > nShow)
    {
        CString t;
        t.Format(_T("... (共 %d 字节)"), nLen);
        s += t;
    }
    return s;
}
