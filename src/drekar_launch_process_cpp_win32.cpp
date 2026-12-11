#include <windows.h>
#include <atomic>
#include <iostream>
#include <thread>
#include <assert.h>

#include "drekar_launch_process_cpp/drekar_launch_process_cpp.h"
// Create a class with a message only window and a drekar message loop

namespace drekar_launch_process_cpp
{
namespace detail
{

class WaitForExitImpl
{
public:

    // Read by the console control handler and the destructor from other threads
    static std::atomic<HWND> m_hwnd;
    // Set when close is requested before the window exists
    std::atomic<bool> close_requested;
    std::thread wait_exit_thread;
    WaitForExitImpl() : close_requested(false) {
        assert(impl_counter == 0);
        impl_counter++;
        m_hwnd = NULL;
    }
    ~WaitForExitImpl() { 
        SendClose(); 
        impl_counter--;          
    }

    static int impl_counter;

    // Create the message window
    BOOL Create(LPCSTR pszClassName, LPCSTR pszWindowName)
    {
        WNDCLASSEXA wcex = { sizeof(WNDCLASSEXA) };
        wcex.cbSize = sizeof(WNDCLASSEXA);
        //wcex.style = CS_HREDRAW | CS_VREDRAW;
        wcex.lpfnWndProc = WaitForExitImpl::WndProc;
        wcex.hInstance = GetModuleHandleA(NULL);
        //wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
        //wcex.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wcex.lpszClassName = pszClassName;
        // The class stays registered after the first window: a second wait reuses it
        if (!RegisterClassExA(&wcex) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return FALSE;
        HWND hwnd = CreateWindowExA(0, pszClassName, pszWindowName, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandleA(NULL), this);
        if (hwnd == NULL)
            return FALSE;
        m_hwnd = hwnd;
        // Close requested while the window was being created
        if (close_requested)
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
        return TRUE;
    }

    void SendClose()
    {
        close_requested = true;
        HWND hwnd = m_hwnd;
        if (hwnd == NULL) return;
        PostMessageA(hwnd, WM_CLOSE, 0, 0);
    }

    // Destroy the message window
    void Destroy()
    {
        HWND hwnd = m_hwnd.exchange(NULL);
        if (hwnd != NULL)
        {
            DestroyWindow(hwnd);
        }
    }

    // Message window procedure
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        WaitForExitImpl* pThis = NULL;
        
        if (uMsg == WM_NCCREATE)
        {
            LPCREATESTRUCT lpcs = reinterpret_cast<LPCREATESTRUCT>(lParam);
            pThis = reinterpret_cast<WaitForExitImpl*>(lpcs->lpCreateParams);
            SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
        }
        else
        {
            pThis = reinterpret_cast<WaitForExitImpl*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
        }

        if (pThis != NULL)
        {
            return pThis->HandleMessage(hwnd, uMsg, wParam, lParam);
        }
        else
        {
            return DefWindowProcA(hwnd, uMsg, wParam, lParam);
        }
    }

    // Message handler
    LRESULT HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        // m_hwnd is not set yet during WM_NCCREATE and WM_CREATE: use the hwnd of the message
        switch (uMsg)
        {
        case WM_DESTROY:
            m_hwnd = NULL;
            OnDestroy();
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            break;
        default:
            return DefWindowProcA(hwnd, uMsg, wParam, lParam);
        }
        return 0;
    }

    
    // Called when the window is destroyed
    void OnDestroy()
    {
        PostQuitMessage(0);
    }

    void RunMessageLoop()
    {
        // Wait for the message window to be destroyed
        MSG msg;
        // GetMessage returns -1 on error
        while (GetMessageA(&msg, NULL, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    // Create a function to override console control events and destroy the window

    static BOOL WINAPI ConsoleHandlerRoutine(DWORD dwCtrlType)
    {
        if (dwCtrlType == CTRL_C_EVENT || dwCtrlType == CTRL_BREAK_EVENT || dwCtrlType == CTRL_CLOSE_EVENT)
        {
            HWND hwnd = m_hwnd;
            if (hwnd == NULL)
                return FALSE;
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
            return TRUE;
        }
        return FALSE;
    }

    // Create function to set console control handler

    BOOL SetConsoleHandlerRoutine()
    {
        return SetConsoleCtrlHandler(WaitForExitImpl::ConsoleHandlerRoutine, TRUE);
    }

    void RemoveConsoleHandlerRoutine()
    {
        SetConsoleCtrlHandler(WaitForExitImpl::ConsoleHandlerRoutine, FALSE);
    }

};

std::atomic<HWND> WaitForExitImpl::m_hwnd(NULL);
int WaitForExitImpl::impl_counter = 0;
}

// Implement WaitForExit

CWaitForExit::CWaitForExit()
{
    impl = new detail::WaitForExitImpl();
}

CWaitForExit::~CWaitForExit()
{
    impl->SendClose();
    if (impl->wait_exit_thread.joinable())
        impl->wait_exit_thread.join();
    delete impl;
    
}


bool CWaitForExit::CallbackWaitForExit(void (*exit_callback)())
{
    if (impl->wait_exit_thread.joinable())
        return false;
    impl->wait_exit_thread = std::thread([this,exit_callback] {
        WaitForExit();
        exit_callback();
    });
    return true;  
}

void CWaitForExit::WaitForExit()
{
    // Create the message window
    if (!impl->Create("drekar_message_window", "drekar_hidden_window"))
    {
        std::cerr << "Failed to create message window" << std::endl;
        return;
    }

    // Set the console control handler
    if (!impl->SetConsoleHandlerRoutine())
    {
        std::cerr << "Failed to set console control handler" << std::endl;
        impl->Destroy();
        return;
    }

    // Run the message loop
    impl->RunMessageLoop();
    impl->RemoveConsoleHandlerRoutine();    
}

}

