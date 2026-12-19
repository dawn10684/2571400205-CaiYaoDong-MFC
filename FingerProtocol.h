// FingerProtocol.h : 指纹模块通信协议封装（AS608/AS508 系列通用）
//
// 协议帧格式（来自《ATK-AS608 指纹识别模块用户手册》）：
//
//   +--------+--------+--------+--------+--------+--------+--------+
//   | 包头   | 地址   | 包标识 | 包长度 | 内容   | 校验和 |      |
//   | 2 字节 | 4 字节 | 1 字节 | 2 字节 | N 字节 | 2 字节 |      |
//   | EF 01  | FF..FF |   01   |  00 xx |  指令  | sum    |      |
//   +--------+--------+--------+--------+--------+--------+--------+
//
//   包长度 = 从包标识算到校验和（含校验和）的字节数
//   校验和 = 包标识 + 包长度 + 内容 逐字节累加，取低 16 位，高字节在前
//
#pragma once
#include "SerialPort.h"

// ---------------------------------------------------------------------------
// 指令码
// ---------------------------------------------------------------------------
#define FP_CMD_GET_IMAGE        0x01    // 采集图像，存入模块内部图像缓存
#define FP_CMD_GEN_CHAR         0x02    // 由图像生成特征，存入 CharBuffer
#define FP_CMD_MATCH            0x03    // 精确比对两个 CharBuffer
#define FP_CMD_SEARCH           0x04    // 在指纹库中搜索特征
#define FP_CMD_REG_MODEL        0x05    // 合并两个特征生成模板
#define FP_CMD_STORE_CHAR       0x06    // 保存模板到模块 Flash
#define FP_CMD_LOAD_CHAR        0x07    // 从 Flash 读模板到 CharBuffer
#define FP_CMD_UP_CHAR          0x08    // 上传特征到上位机
#define FP_CMD_DOWN_CHAR        0x09    // 下载特征到模块
#define FP_CMD_UP_IMAGE         0x0A    // 上传图像到上位机  <-- Up Image 按钮用它
#define FP_CMD_DOWN_IMAGE       0x0B    // 下载图像到模块
#define FP_CMD_DELETE_CHAR      0x0C    // 删除模板
#define FP_CMD_EMPTY            0x0D    // 清空指纹库
#define FP_CMD_READ_SYS_PARA    0x0F    // 读系统参数  <-- 作业里那四个数字
#define FP_CMD_SET_PWD          0x12
#define FP_CMD_VERIFY_PWD       0x13
#define FP_CMD_GET_RANDOM       0x14
#define FP_CMD_READ_TEMPLATE_NUM 0x1D   // 读有效模板数量
#define FP_CMD_LED_CONTROL      0x35

// ---------------------------------------------------------------------------
// 确认码（模块应答包里的执行结果）
// ---------------------------------------------------------------------------
#define FP_OK                   0x00
#define FP_ERR_RECV             0x01
#define FP_ERR_NO_FINGER        0x02    // 传感器上没手指
#define FP_ERR_IMAGE_FAIL       0x03    // 采集图像失败
#define FP_ERR_IMAGE_TOO_DRY    0x04
#define FP_ERR_IMAGE_TOO_WET    0x05
#define FP_ERR_IMAGE_TOO_MESSY  0x06
#define FP_ERR_IMAGE_TOO_FEW    0x07
#define FP_ERR_NOT_MATCH        0x08
#define FP_ERR_NOT_FOUND        0x09
#define FP_ERR_MERGE_FAIL       0x0A
#define FP_ERR_BAD_LOCATION     0x0B
#define FP_ERR_READ_TEMPLATE    0x0C
#define FP_ERR_UP_CHAR_FAIL     0x0D
#define FP_ERR_RECV_LATER       0x0E
#define FP_ERR_UP_IMAGE_FAIL    0x0F
#define FP_ERR_DELETE_FAIL      0x10
#define FP_ERR_EMPTY_FAIL       0x11
#define FP_ERR_BAD_PASSWORD     0x13
#define FP_ERR_NO_VALID_IMAGE   0x15
#define FP_ERR_FLASH            0x18
#define FP_ERR_LIB_FULL         0x1F

// 指纹图像规格：模块内部缓存是 256x288 像素，每像素 4bit（灰度 16 级）
#define FP_IMAGE_WIDTH          256
#define FP_IMAGE_HEIGHT         288
#define FP_IMAGE_BYTES          (FP_IMAGE_WIDTH * FP_IMAGE_HEIGHT / 2)   // 36864

// 读到的系统参数（ReadSysPara 返回 16 字节）
struct FpSysPara
{
    WORD wStatusRegister;    // 偏移 0：状态寄存器
    WORD wSensorType;        // 偏移 1：传感器类型
    WORD wCapacity;          // 偏移 2：指纹库容量（作业里显示的 300）
    WORD wSecurityLevel;     // 偏移 3：安全等级 1~5（作业里显示的 3）
    DWORD dwDeviceAddress;   // 偏移 4：模块地址（占 2 个 word）
    WORD wPacketSizeCode;    // 偏移 6：包大小代码 0/1/2/3 -> 32/64/128/256
    WORD wBaudRateN;         // 偏移 7：波特率 = 9600 * N（115200 -> N=12）
};

class CFingerProtocol
{
public:
    CFingerProtocol();
    ~CFingerProtocol();

    // 绑定一个已打开的串口（不接管它的生命周期）
    void Attach(CSerialPort* pPort) { m_pPort = pPort; }
    CSerialPort* GetPort() const { return m_pPort; }

    // 设置模块地址，默认 0xFFFFFFFF
    void SetAddress(DWORD dwAddr) { m_dwAddress = dwAddr; }

    // ---- 指令 ----
    // 打开设备时调用：连发几条读参数指令，确认模块真的在线
    int  VerifyPassword();                      // 0x13 验证密码（默认 0x00000000）
    int  ReadSysPara(FpSysPara* pPara);         // 0x0F 读系统参数
    int  ReadTemplateNum(WORD* pNum);           // 0x1D 读有效模板数
    int  GenImage();                            // 0x01 采集图像
    int  UpImage(BYTE* pOut, int nOutSize, int* pOutLen = nullptr);  // 0x0A 上传图像（阻塞，较慢）
                                                                    //    pOutLen 回传实际收到的字节数，
                                                                    //    必须看它才能判断是 4bit(36864) 还是 8bit(73728)

    // 上一次 UpImage 的诊断信息（包数、异常原因），写日志用
    const CString& GetLastDiag() const { return m_strLastDiag; }

    // 确认码翻译成中文，直接写进日志
    static CString ConfirmText(int nCode);

    // 把一段字节转成 "EF 01 FF ..." 这种十六进制字符串，调试用
    static CString HexString(const BYTE* pData, int nLen, int nMaxShow = 32);

private:
    // 组装一帧命令包并发送
    bool SendPacket(BYTE bFlag, const BYTE* pParams, int nParamLen,
                    BYTE bCmd, bool bHasCmd);

    // 接收一个应答包：确认码 + 附加数据
    // 返回确认码（0 表示成功），-1 表示通信失败/超时
    int RecvAck(BYTE* pExtra, int nExtraMax, int* pExtraLen,
                DWORD dwTimeoutMs = 3000);

    // 等待并读入指定长度的数据，凑够返回 true
    bool ReadExact(BYTE* pBuffer, int nWant, DWORD dwTimeoutMs);

    CSerialPort* m_pPort;
    DWORD        m_dwAddress;
    CString      m_strLastDiag;   // 上一次 UpImage 的诊断文字
};
