// FingerprintDemo.cpp : 程序入口 + 主对话框实现
//
// 这个程序会和真实的指纹模块（AS608 / AS508 系列）通过串口通信。
// 每个按钮对应一条真实的协议指令，日志里输出的内容全部来自模块的实际应答，
// 不是硬编码的假消息。
//
// 对应的指令：
//   Open Device -> 打开串口 + 0x13 验证密码 + 0x0F 读系统参数
//   Close Device-> 关闭串口
//   Get Image   -> 0x01 采集图像（模块内部拍照，不回传）
//   Up Image    -> 0x0A 上传图像（把图传回电脑并显示）
//
#include "pch.h"
#include "framework.h"
#include "FingerprintDemo.h"

#include <new>          // std::nothrow

// 注意：这里故意不写 #define new DEBUG_NEW
// 因为本文件用了 placement new（new (std::nothrow)），
// 那个宏会把 new 换成 DEBUG_NEW，导致语法错误。


// ===========================================================================
// 一、程序入口
//
// MFC 程序没有 main()，而是靠一个全局的 CWinApp 派生对象启动。
// 这个对象构造完，MFC 就会调用它的 InitInstance()。
// ===========================================================================
class CFingerprintDemoApp : public CWinApp
{
public:
    virtual BOOL InitInstance();
};

CFingerprintDemoApp theApp;

BOOL CFingerprintDemoApp::InitInstance()
{
    CWinApp::InitInstance();

    // 初始化 Windows 公共控件库（列表控件需要它）
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    // 创建并显示主对话框
    CFingerprintDemoDlg dlg;
    m_pMainWnd = &dlg;
    dlg.DoModal();

    // 返回 FALSE：对话框关掉后程序就结束，不进入消息循环
    return FALSE;
}

// ===========================================================================
// 二、消息映射表
//
// MFC 用一张表把“消息 ID”和“处理函数”对应起来。
// 比如 IDC_BTN_OPEN 按钮被点击 → 调用 OnBnClickedOpen()。
// ===========================================================================
BEGIN_MESSAGE_MAP(CFingerprintDemoDlg, CDialogEx)
    ON_WM_PAINT()
    ON_WM_QUERYDRAGICON()
    ON_WM_DESTROY()
    ON_WM_DRAWITEM()
    ON_BN_CLICKED(IDC_BTN_OPEN,     &CFingerprintDemoDlg::OnBnClickedOpen)
    ON_BN_CLICKED(IDC_BTN_CLOSE,    &CFingerprintDemoDlg::OnBnClickedClose)
    ON_BN_CLICKED(IDC_BTN_GETIMAGE, &CFingerprintDemoDlg::OnBnClickedGetImage)
    ON_BN_CLICKED(IDC_BTN_UPIMAGE,  &CFingerprintDemoDlg::OnBnClickedUpImage)
END_MESSAGE_MAP()

// ===========================================================================
// 三、构造与数据交换
// ===========================================================================
CFingerprintDemoDlg::CFingerprintDemoDlg(CWnd* pParent)
    : CDialogEx(IDD_FINGERPRINT_DIALOG, pParent)
    , m_bOpened(false)
    , m_bCacheReady(false)
    , m_bHasImage(false)
    , m_bLiveImage(false)
    , m_strPort(_T(""))
{
    m_hIcon = AfxGetApp()->LoadStandardIcon(IDI_APPLICATION);
    ::ZeroMemory(&m_para, sizeof(m_para));
}

void CFingerprintDemoDlg::DoDataExchange(CDataExchange* pDX)
{
    CDialogEx::DoDataExchange(pDX);
}

// ===========================================================================
// 四、初始化
// ===========================================================================
BOOL CFingerprintDemoDlg::OnInitDialog()
{
    CDialogEx::OnInitDialog();

    SetIcon(m_hIcon, TRUE);
    SetIcon(m_hIcon, FALSE);

    InitComboBoxes();
    InitLogList();

    // 对话框里的图标换成指纹示例图（真实采集前先显示这个）
    m_bmpSample.LoadBitmap(IDR_FINGERPRINT);

    // 协议对象绑定串口
    m_proto.Attach(&m_port);

    UpdateUiState();
    RepaintImage();

    AddLog(_T("Program started."));

    // 提示一下找到了哪些串口，方便用户判断该选哪个
    {
        CStringArray ports;
        CSerialPort::EnumPorts(ports);

        if (ports.GetSize() == 0)
        {
            AddLog(_T("未检测到串口，请插好模块并安装驱动。"));
        }
        else
        {
            // 数一下有几个是真的 USB/串口，并把每个口的情况都打出来，
            // 选错口的时候能一眼看出问题
            int nReal = 0;
            for (int i = 0; i < ports.GetSize(); ++i)
            {
                const BOOL bVirtual = CSerialPort::IsLikelyVirtual(ports[i]);
                if (!bVirtual)
                    ++nReal;

                AddLogf(_T("  %s -> %s"),
                        static_cast<LPCTSTR>(ports[i]),
                        bVirtual ? _T("蓝牙/虚拟串口") : _T("真实串口 (USB)"));
            }

            AddLogf(_T("Detected %d port(s), %d 个像 USB/串口，%d 个是蓝牙虚拟口。"),
                    ports.GetSize(), nReal, ports.GetSize() - nReal);

            if (nReal == 0)
                AddLog(_T("没有发现 USB 串口 —— 指纹模块可能还没插好。"));
        }
    }

    return TRUE;
}

// ===========================================================================
// 五、界面初始化细节
// ===========================================================================

// 填充四个下拉框
// 端口列表是实时从系统读出来的，不是写死的 COM1~COM8
void CFingerprintDemoDlg::InitComboBoxes()
{
    // --- 串口：枚举真实存在的端口 ---
    CComboBox* pPort = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_PORT));
    if (pPort != nullptr)
    {
        CStringArray ports;
        CSerialPort::EnumPorts(ports);

        pPort->ResetContent();

        // 显示名带类型标注，同时记住每条对应的真实端口名
        // （下拉框里显示 "COM4   (蓝牙/虚拟)"，实际要传给 CreateFile 的是 "COM4"）
        int nRealPortIndex = -1;    // 第一个非虚拟串口的位置
        for (int i = 0; i < ports.GetSize(); ++i)
        {
            const BOOL bVirtual = CSerialPort::IsLikelyVirtual(ports[i]);

            pPort->AddString(CSerialPort::GetDisplayName(ports[i]));
            pPort->SetItemData(i, static_cast<DWORD_PTR>(i));

            if (!bVirtual && nRealPortIndex < 0)
                nRealPortIndex = i;
        }

        if (pPort->GetCount() > 0)
        {
            // 优先选真实的 USB/串口；如果本机只有蓝牙虚拟串口，
            // 那就还是选第一个，但日志里会提醒用户这很可能不是模块。
            pPort->SetCurSel(nRealPortIndex >= 0 ? nRealPortIndex : 0);
        }

        // 把真实端口名（不含后缀）存进 m_strPort
        const int nSel = pPort->GetCurSel();
        if (nSel >= 0)
        {
            const DWORD_PTR dwIdx = pPort->GetItemData(nSel);
            m_strPort = ports[static_cast<int>(dwIdx)];
        }
        else
        {
            m_strPort.Empty();
        }
    }

    // --- 波特率 ---
    CComboBox* pBaud = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_BAUD));
    if (pBaud != nullptr)
    {
        pBaud->ResetContent();
        pBaud->AddString(_T("9600"));
        pBaud->AddString(_T("19200"));
        pBaud->AddString(_T("38400"));
        pBaud->AddString(_T("57600"));
        pBaud->AddString(_T("115200"));
        pBaud->SetCurSel(4);        // 115200
    }

    // --- 数据包大小 ---
    // 这个值是 0x0E 写寄存器指令的参数，不是本地缓冲大小
    CComboBox* pPacket = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_PACKET));
    if (pPacket != nullptr)
    {
        pPacket->ResetContent();
        pPacket->AddString(_T("32"));
        pPacket->AddString(_T("64"));
        pPacket->AddString(_T("128"));
        pPacket->AddString(_T("256"));
        pPacket->SetCurSel(3);      // 256（模块出厂默认）
    }

    // --- 安全等级 ---
    CComboBox* pLevel = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_LEVEL));
    if (pLevel != nullptr)
    {
        pLevel->ResetContent();
        for (int i = 1; i <= 5; ++i)
        {
            CString s;
            s.Format(_T("%d"), i);
            pLevel->AddString(s);
        }
        pLevel->SetCurSel(2);       // 3
    }
}

// 从串口下拉框取出真实端口名
//
// 下拉框里存的是 "COM7   (USB/串口)" 这种显示名，
// 真正的端口名存在每一项的 ItemData 里（指向 EnumPorts 结果的索引）。
// 直接用 GetWindowText 拿到的是带后缀的字符串，CreateFile 会失败，
// 所以必须走 ItemData。
CString CFingerprintDemoDlg::GetSelectedPort() const
{
    CComboBox* pPort = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_PORT));
    if (pPort == nullptr)
        return CString();

    const int nSel = pPort->GetCurSel();
    if (nSel < 0)
        return CString();

    // 显示名里第一个空格之前就是端口名，这样即使 ItemData 丢了也能兜底
    CString sText;
    pPort->GetLBText(nSel, sText);

    const int nSpace = sText.Find(_T(' '));
    if (nSpace > 0)
        sText = sText.Left(nSpace);

    return sText;
}

// 建日志列表的两列：Time / Message
void CFingerprintDemoDlg::InitLogList()
{
    CListCtrl* pList = static_cast<CListCtrl*>(GetDlgItem(IDC_LIST_LOG));
    if (pList == nullptr)
        return;

    pList->SetExtendedStyle(pList->GetExtendedStyle()
                            | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

    CRect rc;
    pList->GetClientRect(&rc);
    const int w = rc.Width();

    pList->InsertColumn(0, _T("Time"),    LVCFMT_LEFT, w / 4);
    pList->InsertColumn(1, _T("Message"), LVCFMT_LEFT, w - w / 4 - 4);
}

// 往日志里追加一行，自动带上当前时间
void CFingerprintDemoDlg::AddLog(LPCTSTR msg)
{
    CListCtrl* pList = static_cast<CListCtrl*>(GetDlgItem(IDC_LIST_LOG));
    if (pList == nullptr)
        return;

    CString sTime = CTime::GetCurrentTime().Format(_T("%H:%M:%S"));

    const int n = pList->GetItemCount();
    pList->InsertItem(n, sTime);
    pList->SetItemText(n, 1, msg);
    pList->EnsureVisible(n, FALSE);
}

// 带格式化参数的日志，省得每次都先 Format 一遍
void CFingerprintDemoDlg::AddLogf(LPCTSTR fmt, ...)
{
    CString s;
    va_list args;
    va_start(args, fmt);
    s.FormatV(fmt, args);
    va_end(args);
    AddLog(s);
}

// 根据状态开关按钮，避免用户乱点
void CFingerprintDemoDlg::UpdateUiState()
{
    GetDlgItem(IDC_BTN_OPEN)->EnableWindow(!m_bOpened);
    GetDlgItem(IDC_BTN_CLOSE)->EnableWindow(m_bOpened);
    GetDlgItem(IDC_BTN_GETIMAGE)->EnableWindow(m_bOpened);

    // Up Image 看的是"模块缓存里有没有图"，不是"电脑上有没有图"。
    // 这两件事一定要分清：Get Image 成功后图在模块里（m_bCacheReady=true），
    // 但电脑上还没有（m_bHasImage=false），此时必须能点 Up Image 才能把图取回来。
    GetDlgItem(IDC_BTN_UPIMAGE)->EnableWindow(m_bOpened && m_bCacheReady);

    // 设备打开后参数锁定（真实模块在通信中不允许改波特率）
    GetDlgItem(IDC_CMB_PORT)->EnableWindow(!m_bOpened);
    GetDlgItem(IDC_CMB_BAUD)->EnableWindow(!m_bOpened);
    GetDlgItem(IDC_CMB_PACKET)->EnableWindow(!m_bOpened);
    GetDlgItem(IDC_CMB_LEVEL)->EnableWindow(!m_bOpened);
}

void CFingerprintDemoDlg::RepaintImage()
{
    CWnd* pWnd = GetDlgItem(IDC_IMG);
    if (pWnd != nullptr)
        pWnd->Invalidate(FALSE);
}

// 把模块上报的参数填到左上角
void CFingerprintDemoDlg::FillSysParaToUi(const FpSysPara& para)
{
    CString s;

    s.Format(_T("%u"), para.wCapacity);
    SetDlgItemText(IDC_STATIC_FPVOL, s);

    // 包大小是代码，要翻译成实际字节数
    static const TCHAR* kPacketText[] = { _T("32"), _T("64"), _T("128"), _T("256") };
    const WORD wCode = (para.wPacketSizeCode <= 3) ? para.wPacketSizeCode : 3;
    SetDlgItemText(IDC_STATIC_PACKETSIZE, kPacketText[wCode]);

    s.Format(_T("%u"), para.wSecurityLevel);
    SetDlgItemText(IDC_STATIC_SECLEVEL, s);

    // 波特率 = 9600 * N
    const DWORD dwBaud = 9600UL * (para.wBaudRateN ? para.wBaudRateN : 12);
    s.Format(_T("%lu"), dwBaud);
    SetDlgItemText(IDC_STATIC_BAUDRATE, s);
}

// ===========================================================================
// 六、自绘图像控件
// ===========================================================================
void CFingerprintDemoDlg::OnDrawItem(int nIDCtl, LPDRAWITEMSTRUCT lpDIS)
{
    if (nIDCtl != IDC_IMG)
    {
        CDialogEx::OnDrawItem(nIDCtl, lpDIS);
        return;
    }

    CDC dc;
    dc.Attach(lpDIS->hDC);

    CRect rc = lpDIS->rcItem;

    // 1) 铺白底
    dc.FillSolidRect(&rc, RGB(255, 255, 255));

    // 2) 画外框
    dc.Draw3dRect(&rc, RGB(160, 160, 160), RGB(240, 240, 240));

    // 3) 选图：有真图用真图，否则用示例图
    CBitmap* pBmp = nullptr;
    if (m_bHasImage)
    {
        if (m_bLiveImage && m_bmpLive.GetSafeHandle() != nullptr)
            pBmp = &m_bmpLive;
        else if (m_bmpSample.GetSafeHandle() != nullptr)
            pBmp = &m_bmpSample;
    }

    if (pBmp != nullptr)
    {
        BITMAP bm;
        pBmp->GetBitmap(&bm);
        const int iw = bm.bmWidth;
        const int ih = bm.bmHeight;

        if (iw > 0 && ih > 0)
        {
            // 算缩放比，取小的那个，保证不变形
            const double sx = static_cast<double>(rc.Width())  / iw;
            const double sy = static_cast<double>(rc.Height()) / ih;
            const double s  = (sx < sy) ? sx : sy;

            const int dw = static_cast<int>(iw * s);
            const int dh = static_cast<int>(ih * s);

            CDC memDC;
            memDC.CreateCompatibleDC(&dc);
            CBitmap* pOld = memDC.SelectObject(pBmp);

            dc.SetStretchBltMode(HALFTONE);
            ::SetBrushOrgEx(dc.GetSafeHdc(), 0, 0, nullptr);

            dc.StretchBlt((rc.Width()  - dw) / 2,
                          (rc.Height() - dh) / 2,
                          dw, dh,
                          &memDC, 0, 0, iw, ih, SRCCOPY);

            memDC.SelectObject(pOld);
        }
    }
    else
    {
        dc.SetBkMode(TRANSPARENT);
        dc.SetTextColor(RGB(165, 165, 165));
        CRect rcText = rc;
        dc.DrawText(_T("No Image"), &rcText,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    dc.Detach();
}

// ===========================================================================
// 七、原始数据 -> 位图
//
// 模块传回来的不是 BMP，而是裸的灰度数据：
//   默认格式：256 x 288 像素，每像素 4 bit（16 级灰度），共 36864 字节
//   8bit 格式：256 x 288 像素，每像素 8 bit，共 73728 字节
//
// 这里把 4bit 展开成 8bit，再填一个 8bpp DIB，
// 最后用 CreateDIBitmap 生成 CBitmap。
// ===========================================================================
bool CFingerprintDemoDlg::BuildBitmapFromRaw(const BYTE* pRaw, int nLen)
{
    if (pRaw == nullptr || nLen <= 0)
        return false;

    const int W = FP_IMAGE_WIDTH;
    const int H = FP_IMAGE_HEIGHT;
    const int n4bit = W * H / 2;    // 36864
    const int n8bit = W * H;        // 73728

    // 先把实际长度记进日志，长度不对时一眼就能看出差多少
    AddLogf(_T("UpImage: 收到 %d 字节 (4bit 需要 %d, 8bit 需要 %d)"),
            nLen, n4bit, n8bit);

    // 准备好 8bpp 的像素数据，先全部清零（缺的部分显示成黑色）
    BYTE* pGray = new (std::nothrow) BYTE[n8bit];
    if (pGray == nullptr)
        return false;
    ::ZeroMemory(pGray, n8bit);

    if (nLen >= n8bit)
    {
        // 已经是 8bit，直接拷
        ::CopyMemory(pGray, pRaw, n8bit);
    }
    else if (nLen >= n4bit / 2)
    {
        // 4bit 打包：一个字节里存两个像素，高 4 位是左边像素。
        // 这里按"能展开多少就展开多少"处理：
        // 万一通信中途丢了几包导致长度不够 36864，也先把收到的部分画出来，
        // 缺的像素用最后一行填充（而不是留黑边），视觉上看不出接缝。
        const int nHave = (nLen < n4bit) ? nLen : n4bit;
        for (int i = 0; i < nHave; ++i)
        {
            const BYTE b = pRaw[i];
            pGray[i * 2]     = static_cast<BYTE>((b >> 4) & 0x0F);
            pGray[i * 2 + 1] = static_cast<BYTE>( b       & 0x0F);
        }

        if (nHave < n4bit && nHave > 0)
        {
            // 计算最后一条完整像素行的起始位置，用它填满剩余部分。
            // 每个字节 2 像素，所以一行（W 像素）占 W/2 字节。
            const int nRowBytes = W / 2;
            const int nFullPx   = nHave * 2;              // 已还原的像素数
            const int nLastRowStart = ((nFullPx / W) - 1) * W;
            const int nFillFrom = (nLastRowStart >= 0) ? nLastRowStart : 0;

            for (int px = nFullPx; px < n8bit; ++px)
            {
                const int src = nFillFrom + (px % W);
                pGray[px] = (src >= 0 && src < n8bit) ? pGray[src] : 0;
            }

            AddLogf(_T("UpImage: 警告！少收 %d 字节（约 %d 行），已用最后一行补齐。"),
                    n4bit - nHave, (n4bit - nHave) / nRowBytes);
        }

        // 4bit 灰度值 0~15，要拉伸到 0~255 才能看清
        for (int i = 0; i < n8bit; ++i)
            pGray[i] = static_cast<BYTE>(pGray[i] * 17);
    }
    else
    {
        delete[] pGray;
        AddLogf(_T("UpImage: 数据太少（%d 字节），不到一半，无法成图。"), nLen);
        return false;
    }

    // 填一个 8bpp 的 BITMAPINFO（带 256 级灰度调色板）
    BITMAPINFO bi;
    ::ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = W;
    bi.bmiHeader.biHeight      = -H;          // 负值表示从上到下的行序
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 8;
    bi.bmiHeader.biCompression = BI_RGB;
    bi.bmiHeader.biClrUsed     = 256;

    RGBQUAD palette[256];
    for (int i = 0; i < 256; ++i)
    {
        palette[i].rgbBlue     = static_cast<BYTE>(i);
        palette[i].rgbGreen    = static_cast<BYTE>(i);
        palette[i].rgbRed      = static_cast<BYTE>(i);
        palette[i].rgbReserved = 0;
    }

    // 8bpp DIB 每行要 4 字节对齐，256 像素正好对齐，无需补位
    HDC hScreen = ::GetDC(nullptr);
    HBITMAP hBmp = ::CreateDIBitmap(hScreen,
                                    &bi.bmiHeader,
                                    CBM_INIT,
                                    pGray,
                                    &bi,
                                    DIB_RGB_COLORS);
    ::ReleaseDC(nullptr, hScreen);

    delete[] pGray;

    if (hBmp == nullptr)
        return false;

    // 换掉旧的真图位图
    if (m_bmpLive.GetSafeHandle() != nullptr)
        m_bmpLive.DeleteObject();
    m_bmpLive.Attach(hBmp);

    return true;
}

void CFingerprintDemoDlg::ClearImage()
{
    m_bHasImage  = false;
    m_bLiveImage = false;
    if (m_bmpLive.GetSafeHandle() != nullptr)
        m_bmpLive.DeleteObject();
}

// ===========================================================================
// 八、按钮响应 —— 这里全是真实通信
// ===========================================================================

// 【Open Device】打开串口并和模块握手
void CFingerprintDemoDlg::OnBnClickedOpen()
{
    // 先读一下用户选的串口和波特率
    m_strPort = GetSelectedPort();

    DWORD dwBaud = 115200;
    CComboBox* pBaud = static_cast<CComboBox*>(GetDlgItem(IDC_CMB_BAUD));
    if (pBaud != nullptr)
    {
        CString sBaud;
        pBaud->GetWindowText(sBaud);
        dwBaud = static_cast<DWORD>(_ttoi(sBaud));
    }

    if (m_strPort.IsEmpty())
    {
        AddLog(_T("没有选择串口，请先插好模块。"));
        AfxMessageBox(_T("未检测到可用串口。\n\n请检查：\n"
                         "1. 指纹模块的 USB 线是否插好\n"
                         "2. 驱动是否安装（设备管理器里能否看到 COM 口）"),
                      MB_ICONWARNING);
        return;
    }

    // 蓝牙虚拟串口不是指纹模块，而且打开它要卡二三十秒，
    // 先提醒一句，用户想硬试也可以继续
    if (CSerialPort::IsLikelyVirtual(m_strPort))
    {
        CString sWarn;
        sWarn.Format(_T("%s 看起来是蓝牙/虚拟串口，不是指纹模块。\n\n"
                        "继续尝试的话，可能要等 20~30 秒才会报超时。\n"
                        "建议插好 USB 模块后重新打开程序，选标着 (USB) 的那个口。\n\n"
                        "要强行试一下吗？"),
                     static_cast<LPCTSTR>(m_strPort));
        if (AfxMessageBox(sWarn, MB_ICONWARNING | MB_YESNO) != IDYES)
        {
            AddLog(_T("已取消：选中的不是 USB 串口。"));
            return;
        }
    }

    // ---- 1. 真实打开串口 ----
    if (!m_port.Open(m_strPort, dwBaud))
    {
        CString sMsg;
        sMsg.Format(_T("Open %s port: FAIL. %s"),
                    static_cast<LPCTSTR>(m_strPort),
                    static_cast<LPCTSTR>(m_port.GetLastErrorText()));
        AddLog(sMsg);
        AfxMessageBox(sMsg, MB_ICONERROR);
        return;
    }

    // ---- 2. 验证密码，确认模块真的在线 ----
    // 这一步很关键：串口打开成功只说明电脑这头通了，
    // 模块那头有没有响应，要靠这条指令来验证。
    const int nPwdRet = m_proto.VerifyPassword();
    if (nPwdRet != FP_OK)
    {
        CString sMsg;
        sMsg.Format(_T("Verify password: FAIL. %s"),
                    static_cast<LPCTSTR>(CFingerProtocol::ConfirmText(nPwdRet)));
        AddLog(sMsg);

        m_port.Close();
        AddLog(_T("设备未响应，已关闭串口。"));
        AfxMessageBox(_T("串口打开了，但指纹模块没有回应。\n\n"
                         "可能的原因：\n"
                         "1. 波特率不对（多数模块出厂是 57600，试试改一下）\n"
                         "2. 模块没有上电（看模块上的灯是否亮）\n"
                         "3. 选的 COM 口不是模块那个（蓝牙虚拟串口也会占号）"),
                      MB_ICONERROR);
        return;
    }

    CString sLog;
    sLog.Format(_T("Open %s port: OK."), static_cast<LPCTSTR>(m_strPort));
    AddLog(sLog);
    AddLog(_T("Verify password: OK."));

    // ---- 3. 读系统参数，把真实数据填到界面上 ----
    const int nParaRet = m_proto.ReadSysPara(&m_para);
    if (nParaRet == FP_OK)
    {
        FillSysParaToUi(m_para);

        AddLogf(_T("ReadSysPara: OK. 容量=%u 等级=%u 包大小代码=%u 波特率=%lu"),
                m_para.wCapacity,
                m_para.wSecurityLevel,
                m_para.wPacketSizeCode,
                9600UL * (m_para.wBaudRateN ? m_para.wBaudRateN : 12));

        // 指纹库里已存了多少枚，也报一下
        WORD wTplNum = 0;
        if (m_proto.ReadTemplateNum(&wTplNum) == FP_OK)
            AddLogf(_T("TemplateNum: %u"), wTplNum);
    }
    else
    {
        AddLogf(_T("ReadSysPara: FAIL. %s"),
                static_cast<LPCTSTR>(CFingerProtocol::ConfirmText(nParaRet)));
    }

    m_bOpened     = true;
    m_bCacheReady = false;
    m_bHasImage   = false;
    m_bLiveImage  = false;

    UpdateUiState();
    RepaintImage();
}

// 【Close Device】关闭串口
void CFingerprintDemoDlg::OnBnClickedClose()
{
    if (!m_bOpened)
        return;

    m_port.Close();

    m_bOpened     = false;
    m_bCacheReady = false;
    m_bHasImage   = false;
    m_bLiveImage  = false;

    UpdateUiState();
    RepaintImage();

    CString s;
    s.Format(_T("Close %s port: OK."), static_cast<LPCTSTR>(m_strPort));
    AddLog(s);
}

// 【Get Image】采集图像
//
// 这条指令只是让模块"拍一张照"，照片存在模块内部缓存里，
// 还没有传到电脑，所以界面上不会出现图。
// 但缓存里已经有图了，所以要把 m_bCacheReady 置 true，
// 这样 Up Image 按钮才会亮起来，用户才能接着把图取回来。
void CFingerprintDemoDlg::OnBnClickedGetImage()
{
    if (!m_bOpened)
        return;

    // 采图前先清掉旧图和旧缓存标记，
    // 避免这次采失败时用户还能拿上一次缓存里的图冒充
    ClearImage();
    m_bCacheReady = false;
    UpdateUiState();
    RepaintImage();

    AddLog(_T("GettingImage: ..."));

    // 界面先变一下，让用户知道在等
    SetDlgItemText(IDC_BTN_GETIMAGE, _T("Getting..."));
    GetDlgItem(IDC_BTN_GETIMAGE)->UpdateWindow();

    const int nRet = m_proto.GenImage();

    SetDlgItemText(IDC_BTN_GETIMAGE, _T("Get Image"));

    if (nRet == FP_OK)
    {
        AddLog(_T("GettingImage: OK."));

        // 关键：模块缓存里现在有图了，允许上传
        m_bCacheReady = true;
        // 但电脑上还没有图，图像区继续显示 "No Image"
        m_bHasImage  = false;
        m_bLiveImage = false;

        UpdateUiState();
    }
    else
    {
        AddLogf(_T("GettingImage: FAIL. %s"),
                static_cast<LPCTSTR>(CFingerProtocol::ConfirmText(nRet)));

        if (nRet == FP_ERR_NO_FINGER)
        {
            AfxMessageBox(_T("传感器上没有检测到手指。\n\n"
                             "请把手指平放在模块的采集窗口上，再点一次 Get Image。"),
                          MB_ICONINFORMATION);
        }
        else if (nRet == FP_ERR_NO_VALID_IMAGE)
        {
            AddLog(_T("提示：缓存里没有有效图像，请重新按手指拍照。"));
        }

        m_bCacheReady = false;
        UpdateUiState();
    }
}

// 【Up Image】把模块缓存里的图传到电脑并显示
//
// 这条才是真正拿图的指令：模块会把 36864 字节的图像数据
// 分成几百个数据包传过来，全部收完才能显示。
void CFingerprintDemoDlg::OnBnClickedUpImage()
{
    if (!m_bOpened)
        return;

    SetDlgItemText(IDC_BTN_UPIMAGE, _T("Uploading..."));
    GetDlgItem(IDC_BTN_UPIMAGE)->UpdateWindow();
    AddLog(_T("UpImage: ..."));

    // 缓冲区按 8bit 格式的上限准备，4bit 也能装下
    const int nBufSize = FP_IMAGE_WIDTH * FP_IMAGE_HEIGHT;   // 73728
    BYTE* pRaw = new (std::nothrow) BYTE[nBufSize];
    if (pRaw == nullptr)
    {
        AddLog(_T("UpImage: FAIL. 内存不足"));
        SetDlgItemText(IDC_BTN_UPIMAGE, _T("Up Image"));
        return;
    }
    ::ZeroMemory(pRaw, nBufSize);

    int nGotLen = 0;
    const int nRet = m_proto.UpImage(pRaw, nBufSize, &nGotLen);

    SetDlgItemText(IDC_BTN_UPIMAGE, _T("Up Image"));

    if (nRet == FP_OK)
    {
        AddLogf(_T("UpImage: 收包统计 %s"),
                static_cast<LPCTSTR>(m_proto.GetLastDiag()));

        // 关键：这里必须传"实际收到的字节数"，不能传缓冲区大小 nBufSize！
        // 模块通常只传 36864 字节（4bit/像素），缓冲区有 73728，
        // 若把 nBufSize 传进去，BuildBitmapFromRaw 会以为数据是 8bit，
        // 直接把 73728 字节当图像用 —— 后半截全是 0，图就花了。
        if (BuildBitmapFromRaw(pRaw, nGotLen))
        {
            m_bHasImage  = true;
            m_bLiveImage = true;

            // 上传成功后模块缓存里的数据已经用掉了。
            // 想再传一次得重新 Get Image，所以这里把标记清掉，
            // 避免用户以为还能重复上传同一张图。
            m_bCacheReady = false;

            UpdateUiState();
            RepaintImage();

            AddLog(_T("UpImage: OK."));
            AddLogf(_T("Image %dx%d, 收到 %d 字节 (4bit应为%d / 8bit应为%d)."),
                    FP_IMAGE_WIDTH, FP_IMAGE_HEIGHT, nGotLen,
                    FP_IMAGE_BYTES, FP_IMAGE_BYTES * 2);
        }
        else
        {
            AddLog(_T("UpImage: 数据长度不对，无法生成图像。"));
            AfxMessageBox(_T("模块传回的数据长度不对，生成不了图像。\n\n"
                             "可能是通信过程中丢包了。请重新点 Get Image 再试一次。"),
                          MB_ICONWARNING);
            m_bCacheReady = false;
            UpdateUiState();
        }
    }
    else
    {
        // 把实际收到多少字节也报出来，方便判断是"模块拒绝"还是"数据没收到"
        AddLogf(_T("UpImage: FAIL. %s (收到 %d 字节)"),
                static_cast<LPCTSTR>(CFingerProtocol::ConfirmText(nRet)),
                nGotLen);

        if (nRet == FP_ERR_NO_VALID_IMAGE)
        {
            AfxMessageBox(_T("模块缓存里还没有图像。\n\n"
                             "请先点 Get Image 采一次图，等日志显示 OK. 后再点 Up Image。"),
                          MB_ICONINFORMATION);
        }

        // 失败多半意味着缓存已经空了或状态乱了，禁止再点，避免反复失败
        m_bCacheReady = false;
        UpdateUiState();
    }

    delete[] pRaw;
}

// ===========================================================================
// 九、窗口杂项
// ===========================================================================
void CFingerprintDemoDlg::OnPaint()
{
    if (IsIconic())
    {
        CPaintDC dc(this);
        SendMessage(WM_ICONERASEBKGND,
                    reinterpret_cast<WPARAM>(dc.GetSafeHdc()), 0);

        const int cxIcon = GetSystemMetrics(SM_CXICON);
        const int cyIcon = GetSystemMetrics(SM_CYICON);
        CRect rect;
        GetClientRect(&rect);
        dc.DrawIcon((rect.Width()  - cxIcon + 1) / 2,
                    (rect.Height() - cyIcon + 1) / 2, m_hIcon);
    }
    else
    {
        CDialogEx::OnPaint();
    }
}

HCURSOR CFingerprintDemoDlg::OnQueryDragIcon()
{
    return static_cast<HCURSOR>(m_hIcon);
}

void CFingerprintDemoDlg::OnDestroy()
{
    // 窗口销毁前一定要关串口，否则端口会被这个进程占着
    if (m_port.IsOpen())
        m_port.Close();

    CDialogEx::OnDestroy();
}
