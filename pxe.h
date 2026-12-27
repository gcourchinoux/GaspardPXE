#ifndef PXE_H
#define PXE_H

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <string>
#include <thread>

constexpr UINT logMessage = WM_APP + 1;

struct Adapter
{
    std::wstring name;
    ULONG        index;
    ULONG        address;
    unsigned     prefix;
};

enum class BootProfile
{
    image,
    freeBsd,
    netBsd,
    reactOs,
    windowsSetup
};

struct ImageFile
{
    unsigned long long offset{};
    unsigned long long size{};
};

struct WindowsMedia
{
    ImageFile boot;
    ImageFile install;
    bool      esd{};
};

bool ReadWindowsMedia(HANDLE iso, unsigned long long size, WindowsMedia& media);

class Server
{
public:
    ~Server();
    bool Start(HWND                window,
               const Adapter&      adapter,
               const std::wstring& image,
               const std::wstring& publicFolder = {},
               bool                nativeBios   = false,
               BootProfile         profile      = BootProfile::image,
               const std::wstring& nfsRoot      = {},
               bool                french       = false);
    void Stop();

private:
    void Log(const std::wstring& message) const;
    void Dhcp();
    void Tftp();
    void Http();

    HWND               window_{};
    Adapter            adapter_{};
    std::atomic<bool>  stopping_{ true };
    SOCKET             dhcp_{ INVALID_SOCKET };
    SOCKET             tftp_{ INVALID_SOCKET };
    SOCKET             http_{ INVALID_SOCKET };
    HANDLE             image_{ INVALID_HANDLE_VALUE };
    unsigned long long imageSize_{};
    std::string        baseUrl_;
    std::string        imageUrl_;
    std::string        bootScript_;
    WindowsMedia       windowsMedia_;
    std::string        wimboot_;
    std::string        winpeClient_;
    std::string        winpeStartup_;
    BootProfile        profile_{};
    std::string        nfsRoot_;
    ULONG              nfsAddress_{};
    std::string        netBsdKernel_;
    bool               french_{};
    std::string        pxeLinux_;
    std::string        chainModule_;
    std::string        freeLoader_;
    std::wstring       publicRoot_;
    const char*        biosName_{};
    std::string        bios_;
    std::string        uefi_;
    std::thread        dhcpThread_;
    std::thread        tftpThread_;
    std::thread        httpThread_;
};

#endif
