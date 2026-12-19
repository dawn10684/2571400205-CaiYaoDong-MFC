// SerialPort.h : Win32 串口封装
//
// 只做最基础的事情：打开串口、设置参数、读写字节。
// 不用 MFC 的 CSerialFile 之类的东西，直接用 Win32 API，
// 这样每一行做了什么都能对上《Windows 程序设计》课本。
//
#pragma once

class CSerialPort
{
public:
    CSerialPort();
    ~CSerialPort();

    // 打开串口。pszPort 形如 _T("COM4")，dwBaud 是波特率
    // 成功返回 true，失败可以调 GetLastErrorText() 看原因
    bool Open(LPCTSTR pszPort, DWORD dwBaud = 115200);
    void Close();
    bool IsOpen() const { return m_hComm != INVALID_HANDLE_VALUE; }

    // 写一段数据，返回实际写出的字节数
    int  Write(const BYTE* pData, int nLen);

    // 读数据：最多读 nMax 字节，超时 dwTimeoutMs 毫秒后返回
    // 返回值是实际读到的字节数，0 表示超时没数据，-1 表示出错
    int  Read(BYTE* pBuffer, int nMax, DWORD dwTimeoutMs = 1000);

    // 丢掉缓冲区里残留的数据（打开串口后、发指令前都该调一次）
    void Purge();

    // 把 GetLastError() 翻译成中文描述，方便显示在日志里
    CString GetLastErrorText() const;

    // 枚举本机所有串口，填进 list（自动排序）
    static void EnumPorts(CStringArray& list);

    // 判断某个串口是不是"可疑的虚拟串口"（蓝牙、调制解调器之类）。
    // 这类端口 CreateFile 时可能要等 20~30 秒才超时，而且肯定不是指纹模块。
    static bool IsLikelyVirtual(LPCTSTR pszPort);

    // 给下拉框用：返回 "COM7  (USB)" 这样的友好显示名
    static CString GetDisplayName(LPCTSTR pszPort);

private:
    HANDLE  m_hComm;
    DWORD   m_dwLastError;
};
