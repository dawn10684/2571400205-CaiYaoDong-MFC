// SerialPort.cpp : Win32 串口封装实现
#include "pch.h"
#include "framework.h"
#include "SerialPort.h"

CSerialPort::CSerialPort()
    : m_hComm(INVALID_HANDLE_VALUE)
    , m_dwLastError(0)
{
}

CSerialPort::~CSerialPort()
{
    Close();
}

// ---------------------------------------------------------------------------
// 打开串口
//
// 关键点：COM10 及以上的端口号，必须写成 \\.\COM10 这种形式，
// 否则 CreateFile 会失败。这就是为什么要拼 "\\\\.\\" 前缀。
// ---------------------------------------------------------------------------
bool CSerialPort::Open(LPCTSTR pszPort, DWORD dwBaud)
{
    Close();
    m_dwLastError = 0;

    CString sPath;
    sPath.Format(_T("\\\\.\\%s"), pszPort);

    m_hComm = ::CreateFile(sPath,
                           GENERIC_READ | GENERIC_WRITE,
                           0,                       // 串口不能共享
                           nullptr,                 // 默认安全属性
                           OPEN_EXISTING,
                           0,
                           nullptr);

    if (m_hComm == INVALID_HANDLE_VALUE)
    {
        m_dwLastError = ::GetLastError();
        return false;
    }

    // --- 配置串口参数 ---
    DCB dcb;
    ::ZeroMemory(&dcb, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);

    if (!::GetCommState(m_hComm, &dcb))
    {
        m_dwLastError = ::GetLastError();
        Close();
        return false;
    }

    dcb.BaudRate = dwBaud;
    dcb.ByteSize = 8;              // 8 位数据位
    dcb.Parity   = NOPARITY;       // 无校验
    dcb.StopBits = ONESTOPBIT;     // 1 位停止位
    dcb.fBinary  = TRUE;
    dcb.fParity  = FALSE;
    dcb.fOutxCtsFlow    = FALSE;   // 不用硬件流控
    dcb.fOutxDsrFlow    = FALSE;
    dcb.fDtrControl     = DTR_CONTROL_ENABLE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutX           = FALSE;   // 不用软件流控
    dcb.fInX            = FALSE;
    dcb.fRtsControl     = RTS_CONTROL_ENABLE;
    dcb.fAbortOnError   = FALSE;

    if (!::SetCommState(m_hComm, &dcb))
    {
        m_dwLastError = ::GetLastError();
        Close();
        return false;
    }

    // --- 设置超时 ---
    // 只设总超时，读的时候由 ReadFile 自己控制
    COMMTIMEOUTS to;
    ::ZeroMemory(&to, sizeof(to));
    to.ReadIntervalTimeout         = 30;    // 两字节之间最多等 30ms
    to.ReadTotalTimeoutMultiplier  = 0;
    to.ReadTotalTimeoutConstant    = 500;   // 一次读最多等 500ms
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant   = 1000;

    if (!::SetCommTimeouts(m_hComm, &to))
    {
        m_dwLastError = ::GetLastError();
        Close();
        return false;
    }

    // 告诉驱动：缓冲区给大一点（指纹图有 7 万多字节）
    ::SetupComm(m_hComm, 64 * 1024, 64 * 1024);

    Purge();
    return true;
}

void CSerialPort::Close()
{
    if (m_hComm != INVALID_HANDLE_VALUE)
    {
        ::CloseHandle(m_hComm);
        m_hComm = INVALID_HANDLE_VALUE;
    }
}

// ---------------------------------------------------------------------------
// 写数据
// ---------------------------------------------------------------------------
int CSerialPort::Write(const BYTE* pData, int nLen)
{
    if (!IsOpen() || pData == nullptr || nLen <= 0)
        return 0;

    DWORD dwWritten = 0;
    if (!::WriteFile(m_hComm, pData, static_cast<DWORD>(nLen),
                     &dwWritten, nullptr))
    {
        m_dwLastError = ::GetLastError();
        return -1;
    }
    return static_cast<int>(dwWritten);
}

// ---------------------------------------------------------------------------
// 读数据
//
// ReadFile 会阻塞到：读满 nMax 字节 / 超时 / 出错。
// 指纹图有 73728 字节，一次读不完，所以调用方要循环调用本函数累积。
// ---------------------------------------------------------------------------
int CSerialPort::Read(BYTE* pBuffer, int nMax, DWORD /*dwTimeoutMs*/)
{
    if (!IsOpen() || pBuffer == nullptr || nMax <= 0)
        return -1;

    DWORD dwRead = 0;
    if (!::ReadFile(m_hComm, pBuffer, static_cast<DWORD>(nMax),
                    &dwRead, nullptr))
    {
        m_dwLastError = ::GetLastError();
        return -1;
    }
    return static_cast<int>(dwRead);
}

// ---------------------------------------------------------------------------
// 清空收发缓冲区
//
// 为什么要清：上一次通信失败时，可能还有半截数据留在缓冲区里，
// 不清掉的话，下一次读到的第一帧就是错的。
// ---------------------------------------------------------------------------
void CSerialPort::Purge()
{
    if (IsOpen())
        ::PurgeComm(m_hComm, PURGE_RXCLEAR | PURGE_TXCLEAR);
}

CString CSerialPort::GetLastErrorText() const
{
    CString s;
    switch (m_dwLastError)
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        s = _T("端口不存在（检查模块是否插好、驱动是否安装）");
        break;
    case ERROR_ACCESS_DENIED:
        s = _T("端口被占用（可能被其他程序打开了）");
        break;
    case ERROR_INVALID_HANDLE:
        s = _T("句柄无效");
        break;
    case ERROR_GEN_FAILURE:
        s = _T("设备未响应（USB 线松动或模块没上电）");
        break;
    case ERROR_SEM_TIMEOUT:
        s = _T("操作超时");
        break;
    case 0:
        s = _T("未知错误");
        break;
    default:
        s.Format(_T("错误代码 %lu"), m_dwLastError);
        break;
    }
    return s;
}

// ---------------------------------------------------------------------------
// 枚举本机串口
//
// 从注册表 HARDWARE\DEVICEMAP\SERIALCOMM 读，
// 这里面登记了所有真实存在的串口（含蓝牙虚拟串口、USB 转串口）。
// ---------------------------------------------------------------------------
void CSerialPort::EnumPorts(CStringArray& list)
{
    list.RemoveAll();

    HKEY hKey = nullptr;
    if (::RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                       _T("HARDWARE\\DEVICEMAP\\SERIALCOMM"),
                       0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        return;
    }

    // 值是 "COM4" 这种名字，最多 256 字节够了
    TCHAR szName[256];
    BYTE  szData[256];
    DWORD dwIndex = 0;

    while (true)
    {
        DWORD dwNameLen = 256;
        DWORD dwDataLen = sizeof(szData);
        DWORD dwType    = 0;

        LONG lRet = ::RegEnumValue(hKey, dwIndex, szName, &dwNameLen,
                                   nullptr, &dwType, szData, &dwDataLen);
        if (lRet != ERROR_SUCCESS)
            break;

        if (dwType == REG_SZ || dwType == REG_MULTI_SZ)
        {
            CString sPort(reinterpret_cast<LPCTSTR>(szData));
            if (!sPort.IsEmpty())
                list.Add(sPort);
        }
        ++dwIndex;
    }
    ::RegCloseKey(hKey);

    // 简单冒泡排序，让 COM2 排在 COM10 前面
    for (int i = 0; i < list.GetSize() - 1; ++i)
    {
        for (int j = 0; j < list.GetSize() - 1 - i; ++j)
        {
            if (list[j] > list[j + 1])
            {
                CString tmp = list[j];
                list[j]     = list[j + 1];
                list[j + 1] = tmp;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 判断是不是虚拟串口
//
// 注册表里每个串口都对应一个设备路径，值长这样：
//     \Device\BthModem0        -> 蓝牙串口（虚拟的，没有实物）
//     \Device\Serial0          -> 主板自带的真串口
//     \Device\USBSER000        -> USB 转串口（指纹模块就是这种）
//
// 为什么要判断：蓝牙虚拟串口在 CreateFile 时会一路等下去，
// 实测要 20~30 秒才返回"操作超时"(错误码 121)，
// 界面上就表现为程序卡死。提前识别出来给用户警告，体验会好很多。
// ---------------------------------------------------------------------------
bool CSerialPort::IsLikelyVirtual(LPCTSTR pszPort)
{
    if (pszPort == nullptr || *pszPort == 0)
        return false;

    HKEY hKey = nullptr;
    if (::RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                       _T("HARDWARE\\DEVICEMAP\\SERIALCOMM"),
                       0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        return false;
    }

    TCHAR szName[256];
    BYTE  szData[512];
    DWORD dwIndex = 0;
    bool  bVirtual = false;

    while (true)
    {
        DWORD dwNameLen = 256;
        DWORD dwDataLen = sizeof(szData);
        DWORD dwType    = 0;

        if (::RegEnumValue(hKey, dwIndex, szName, &dwNameLen,
                           nullptr, &dwType, szData, &dwDataLen) != ERROR_SUCCESS)
            break;

        if (dwType == REG_SZ || dwType == REG_MULTI_SZ)
        {
            CString sPort(reinterpret_cast<LPCTSTR>(szData));
            if (sPort.CompareNoCase(pszPort) == 0)
            {
                // 名字里没找到，再看设备路径
                if (::_tcsstr(szName, _T("BthModem")) != nullptr ||
                    ::_tcsstr(szName, _T("Bth"))      != nullptr ||
                    ::_tcsstr(szName, _T("Modem"))    != nullptr ||
                    ::_tcsstr(szName, _T("VCP"))      != nullptr)
                {
                    bVirtual = true;
                }
                break;
            }
        }
        ++dwIndex;
    }
    ::RegCloseKey(hKey);
    return bVirtual;
}

// 给下拉框拼显示名，让用户一眼看出哪个才可能是模块
//
// 后缀故意写得短：下拉框本身不宽，"COM4   (蓝牙/虚拟)" 会被截断成
// "COM4   (蓝牙/..."，反而看不出重点。
CString CSerialPort::GetDisplayName(LPCTSTR pszPort)
{
    CString s(pszPort);
    s += IsLikelyVirtual(pszPort) ? _T(" (虚拟)") : _T(" (USB)");
    return s;
}
