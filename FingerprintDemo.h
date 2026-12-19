// FingerprintDemo.h : 主对话框类的声明
//
// 这是整个程序的“总纲”：类里声明了
//   1) 界面控件对应的处理函数（消息响应）
//   2) 程序运行时的状态变量（是否已打开设备、是否已取到图）
//   3) 串口和协议对象
//
#pragma once

#include "Resource.h"
#include "SerialPort.h"
#include "FingerProtocol.h"

// CFingerprintDemoDlg
// 对应作业要求的“简单的 MFC 程序”：一个对话框 + 若干控件 + 一个日志列表。
// 与真实指纹模块通信的部分交给 m_port（串口）和 m_proto（协议）。
class CFingerprintDemoDlg : public CDialogEx
{
public:
    explicit CFingerprintDemoDlg(CWnd* pParent = nullptr);

    enum { IDD = IDD_FINGERPRINT_DIALOG };

protected:
    // ---- MFC 框架自动调用的函数 ----
    virtual void DoDataExchange(CDataExchange* pDX);
    virtual BOOL OnInitDialog();

    // ---- 消息响应函数（afx_msg 是给 ClassWizard 看的标记）----
    afx_msg void OnPaint();
    afx_msg HCURSOR OnQueryDragIcon();
    afx_msg void OnDrawItem(int nIDCtl, LPDRAWITEMSTRUCT lpDrawItemStruct);
    afx_msg void OnBnClickedOpen();
    afx_msg void OnBnClickedClose();
    afx_msg void OnBnClickedGetImage();
    afx_msg void OnBnClickedUpImage();
    afx_msg void OnDestroy();

    DECLARE_MESSAGE_MAP()

private:
    // ---- 界面辅助函数 ----
    void InitComboBoxes();      // 填充四个下拉框
    void InitLogList();         // 建日志列表的两列
    void AddLog(LPCTSTR msg);   // 往日志列表追加一行（自动带时间）
    void AddLogf(LPCTSTR fmt, ...);  // 带格式化的版本
    void UpdateUiState();       // 按状态刷新按钮可用性
    void RepaintImage();        // 通知图像区重画

    // 从串口下拉框取出"真实的端口名"（如 COM7）
    // 下拉框里显示的是 "COM7   (USB/串口)"，带后缀，不能直接拿去 CreateFile
    CString GetSelectedPort() const;

    // ---- 硬件信息显示 ----
    // 把模块上报的系统参数填到左上角那四个格子里
    void FillSysParaToUi(const FpSysPara& para);

    // ---- 图像处理 ----
    // 把模块传来的原始灰度数据转成位图
    // 模块默认 256x288、每像素 4bit（36864 字节）；若设成 8bit 则 73728 字节，两种都支持
    bool BuildBitmapFromRaw(const BYTE* pRaw, int nLen);
    void ClearImage();

    // ---- 通信 ----
    CSerialPort     m_port;         // 串口
    CFingerProtocol m_proto;        // 协议
    FpSysPara       m_para;         // 模块上报的系统参数

    // ---- 程序状态 ----
    // 这三个状态必须分开记，不能混用：
    bool     m_bOpened;         // 串口是否已打开
    bool     m_bCacheReady;     // 模块内部缓存里有没有一张可上传的图
                                //   -> 控制 Up Image 按钮是否可点
    bool     m_bHasImage;       // 电脑上是否已经收到图（即界面上有图）
                                //   -> 控制图像区画真图还是画 "No Image"
    bool     m_bLiveImage;      // true=模块采回来的真图，false=资源里的示例图
    CString  m_strPort;         // 当前串口号，如 "COM7"

    CBitmap  m_bmpSample;       // 资源里的示例指纹图
    CBitmap  m_bmpLive;         // 从模块采回来的真实指纹图

    HICON    m_hIcon;           // 窗口图标
};
