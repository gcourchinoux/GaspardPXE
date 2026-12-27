#include "pxe.h"

#include <commctrl.h>
#include <commdlg.h>
#include <iphlpapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <vector>

namespace
{

    constexpr int chooseId  = 101;
    constexpr int refreshId = 102;
    constexpr int startId   = 103;
    constexpr int stopId    = 104;

    constexpr int pxeId      = 105;
    constexpr int publicId   = 106;
    constexpr int folderId   = 107;
    constexpr int profileId  = 108;
    constexpr int languageId = 109;

    const wchar_t* Text(bool french, const wchar_t* english, const wchar_t* frenchText)
    {
        return french ? frenchText : english;
    }

    class App
    {
    public:
        LRESULT Message(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    private:
        HWND Control(
            const wchar_t* type, const wchar_t* text, DWORD style, DWORD extended = 0, int id = 0);
        void        Layout(int width, int height);
        void        Refresh();
        void        Pick();
        BootProfile Profile() const;
        void        PickFolder();
        bool        Checked(HWND control) const;
        bool        French() const;
        void        SetLanguage(bool french);
        void        Start();
        void        Append(const std::wstring& message);
        void        Running(bool running);

        HWND                 window_{};
        HWND                 languageLabel_{};
        HWND                 languageCombo_{};
        HWND                 imageLabel_{};
        HWND                 imageEdit_{};
        HWND                 choose_{};
        HWND                 adapterLabel_{};
        HWND                 adapterCombo_{};
        HWND                 refresh_{};
        HWND                 biosLabel_{};
        HWND                 biosCombo_{};
        HWND                 profileLabel_{};
        HWND                 profileCombo_{};
        HWND                 nfsLabel_{};
        HWND                 nfsEdit_{};
        HWND                 publicCheck_{};
        HWND                 publicEdit_{};
        HWND                 folder_{};
        HWND                 start_{};
        HWND                 stop_{};
        HWND                 log_{};
        HFONT                font_{};
        UINT                 dpi_{ 96 };
        std::vector<Adapter> adapters_;
        std::wstring         image_;
        std::wstring         publicFolder_;
        Server               server_;
    };

    HWND App::Control(const wchar_t* type, const wchar_t* text, DWORD style, DWORD extended, int id)
    {
        const HWND control = CreateWindowExW(extended,
                                             type,
                                             text,
                                             WS_CHILD | WS_VISIBLE | style,
                                             0,
                                             0,
                                             0,
                                             0,
                                             window_,
                                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                             GetModuleHandleW(nullptr),
                                             nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        return control;
    }

    void App::Layout(int width, int height)
    {
        const auto px = [this](int value)
        {
            return MulDiv(value, dpi_, 96);
        };
        const int left   = px(14);
        const int right  = width - left;
        const int label  = px(112);
        const int button = px(102);
        const int gap    = px(8);
        MoveWindow(languageLabel_, left, px(19), label - gap, px(24), TRUE);
        MoveWindow(languageCombo_, left + label, px(14), px(180), px(150), TRUE);
        const auto row = [&](HWND title, HWND field, HWND action, int y, int fieldHeight)
        {
            MoveWindow(title, left, px(y + 5), label - gap, px(24), TRUE);
            MoveWindow(field,
                       left + label,
                       px(y),
                       std::max(1, right - button - gap - left - label),
                       px(fieldHeight),
                       TRUE);
            MoveWindow(action, right - button, px(y), button, px(27), TRUE);
        };
        row(imageLabel_, imageEdit_, choose_, 50, 27);
        row(adapterLabel_, adapterCombo_, refresh_, 86, 240);
        row(publicCheck_, publicEdit_, folder_, 122, 27);
        MoveWindow(biosLabel_, left, px(162), label - gap, px(24), TRUE);
        MoveWindow(
            biosCombo_, left + label, px(157), std::max(1, right - left - label), px(150), TRUE);
        MoveWindow(profileLabel_, left, px(197), label - gap, px(24), TRUE);
        MoveWindow(
            profileCombo_, left + label, px(192), std::max(1, right - left - label), px(150), TRUE);
        MoveWindow(nfsLabel_, left, px(232), label - gap, px(24), TRUE);
        MoveWindow(
            nfsEdit_, left + label, px(227), std::max(1, right - left - label), px(27), TRUE);
        MoveWindow(start_, left, px(265), button, px(28), TRUE);
        MoveWindow(stop_, left + button + gap, px(265), button, px(28), TRUE);
        MoveWindow(
            log_, left, px(306), std::max(1, right - left), std::max(1, height - px(320)), TRUE);
    }

    void App::Refresh()
    {
        ULONG      previousAddress = 0;
        ULONG      previousIndex   = 0;
        const auto previous        = SendMessageW(adapterCombo_, CB_GETCURSEL, 0, 0);
        if (previous >= 0 && static_cast<size_t>(previous) < adapters_.size())
        {
            previousAddress = adapters_[previous].address;
            previousIndex   = adapters_[previous].index;
        }
        adapters_.clear();
        SendMessageW(adapterCombo_, CB_RESETCONTENT, 0, 0);
        ULONG             bytes = 15000;
        ULONG             result;
        std::vector<BYTE> buffer;
        do
        {
            buffer.resize(bytes);
            result = GetAdaptersAddresses(
                AF_INET,
                GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                nullptr,
                reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()),
                &bytes);
        } while (result == ERROR_BUFFER_OVERFLOW);

        size_t selection = 0;
        if (result == NO_ERROR)
        {
            for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter;
                 adapter       = adapter->Next)
            {
                MIB_IF_ROW2 row{};
                row.InterfaceLuid = adapter->Luid;
                if (adapter->OperStatus != IfOperStatusUp || GetIfEntry2(&row) != NO_ERROR
                    || !row.InterfaceAndOperStatusFlags.HardwareInterface)
                {
                    continue;
                }
                for (auto* entry = adapter->FirstUnicastAddress; entry; entry = entry->Next)
                {
                    const auto  prefix = entry->OnLinkPrefixLength;
                    const auto* address =
                        reinterpret_cast<const sockaddr_in*>(entry->Address.lpSockaddr);
                    if (address->sin_family != AF_INET || prefix == 0 || prefix > 30
                        || entry->DadState != IpDadStatePreferred)
                    {
                        continue;
                    }
                    wchar_t ip[INET_ADDRSTRLEN]{};
                    InetNtopW(AF_INET, &address->sin_addr, ip, _countof(ip));
                    std::wstring name  = adapter->FriendlyName;
                    const auto   label = name + L"  (" + ip + L"/" + std::to_wstring(prefix) + L")";
                    if (SendMessageW(
                            adapterCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()))
                        < 0)
                    {
                        continue;
                    }
                    if (address->sin_addr.s_addr == previousAddress
                        && adapter->IfIndex == previousIndex)
                    {
                        selection = adapters_.size();
                    }
                    adapters_.push_back(
                        { std::move(name), adapter->IfIndex, address->sin_addr.s_addr, prefix });
                }
            }
        }

        if (adapters_.empty())
        {
            Append(Text(French(),
                        L"No active physical adapter with a usable IPv4 address.",
                        L"Aucune interface physique active avec une IPv4 utilisable."));
        }
        else
        {
            SendMessageW(adapterCombo_, CB_SETCURSEL, selection, 0);
        }
        Running(false);
    }

    BootProfile App::Profile() const
    {
        return static_cast<BootProfile>(SendMessageW(profileCombo_, CB_GETCURSEL, 0, 0));
    }

    void App::Pick()
    {
        wchar_t       filename[32768]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner   = window_;
        const auto profile = Profile();
        dialog.lpstrFilter =
            profile == BootProfile::freeBsd ? Text(French(),
                                                   L"FreeBSD loader (pxeboot)\0pxeboot\0",
                                                   L"Chargeur FreeBSD (pxeboot)\0pxeboot\0")
            : profile == BootProfile::netBsd
                ? Text(French(),
                       L"NetBSD loader (pxeboot_ia32.bin)\0pxeboot_ia32.bin\0",
                       L"Chargeur NetBSD (pxeboot_ia32.bin)\0pxeboot_ia32.bin\0")
            : profile == BootProfile::windowsSetup ? Text(French(),
                                                          L"Windows installation (*.iso)\0*.iso\0",
                                                          L"Installation Windows (*.iso)\0*.iso\0")
            : profile == BootProfile::reactOs
                ? Text(French(),
                       L"ReactOS LiveCD (*.iso)\0*.iso\0",
                       L"ReactOS LiveCD (*.iso)\0*.iso\0")
                : Text(French(),
                       L"ISO or IMG images (*.iso;*.img)\0*.iso;*.img\0",
                       L"Images ISO ou IMG (*.iso;*.img)\0*.iso;*.img\0");
        dialog.lpstrFile = filename;
        dialog.nMaxFile  = _countof(filename);
        dialog.Flags     = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&dialog))
        {
            const std::filesystem::path path(filename);
            const auto                  extension = path.extension();
            const auto                  name      = path.filename();
            const auto                  matches   = [](const auto& actual, const wchar_t* expected)
            {
                return _wcsicmp(actual.c_str(), expected) == 0;
            };
            const bool valid = profile == BootProfile::freeBsd  ? matches(name, L"pxeboot")
                               : profile == BootProfile::netBsd ? matches(name, L"pxeboot_ia32.bin")
                               : profile == BootProfile::reactOs || profile == BootProfile::windowsSetup
                                   ? matches(extension, L".iso")
                                   : matches(extension, L".iso") || matches(extension, L".img");
            if (!valid)
            {
                Append(Text(French(),
                            L"The selected file does not match the PXE profile.",
                            L"Le fichier choisi ne correspond pas au profil PXE."));
                return;
            }
            image_ = filename;
            SetWindowTextW(imageEdit_, filename);
            Running(false);
        }
        else if (const auto error = CommDlgExtendedError())
        {
            Append(std::wstring(Text(
                       French(), L"Unable to open the file (", L"Impossible d'ouvrir le fichier ("))
                   + std::to_wstring(error) + L").");
        }
    }

    void App::PickFolder()
    {
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(initialized))
        {
            Append(Text(French(),
                        L"Unable to initialize the folder picker.",
                        L"Impossible d'initialiser le dialogue de dossier."));
            return;
        }

        const auto select = [this]() -> HRESULT
        {
            Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
            HRESULT                                 result = CoCreateInstance(CLSID_FileOpenDialog,
                                              nullptr,
                                              CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(dialog.GetAddressOf()));
            if (FAILED(result))
                return result;
            result = dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            if (FAILED(result))
                return result;
            dialog->SetTitle(Text(
                French(), L"Choose the public HTTP folder", L"Choisir le dossier public HTTP"));
            result = dialog->Show(window_);
            if (FAILED(result))
                return result;
            Microsoft::WRL::ComPtr<IShellItem> item;
            result = dialog->GetResult(item.GetAddressOf());
            if (FAILED(result))
                return result;
            PWSTR path = nullptr;
            result     = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
            if (SUCCEEDED(result))
            {
                publicFolder_ = path;
                CoTaskMemFree(path);
                SetWindowTextW(publicEdit_, publicFolder_.c_str());
                Running(false);
            }
            return result;
        };
        const HRESULT result = select();
        CoUninitialize();
        if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            Append(Text(French(),
                        L"Unable to select the public folder.",
                        L"Impossible de s\u00e9lectionner le dossier public."));
        }
    }

    bool App::Checked(HWND control) const
    {
        return SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
    }

    bool App::French() const
    {
        return SendMessageW(languageCombo_, CB_GETCURSEL, 0, 0) == 1;
    }

    void App::SetLanguage(bool french)
    {
        SetWindowTextW(languageLabel_, Text(french, L"Language", L"Langue"));
        SetWindowTextW(choose_, Text(french, L"Browse...", L"Parcourir..."));
        SetWindowTextW(adapterLabel_, Text(french, L"Adapter", L"Interface"));
        SetWindowTextW(refresh_, Text(french, L"Refresh", L"Actualiser"));
        SetWindowTextW(publicCheck_, Text(french, L"Public HTTP", L"HTTP public"));
        SetWindowTextW(folder_, Text(french, L"Folder...", L"Dossier..."));
        SetWindowTextW(biosLabel_, Text(french, L"BIOS loader", L"Chargeur BIOS"));
        SetWindowTextW(profileLabel_, Text(french, L"PXE profile", L"Profil PXE"));
        SetWindowTextW(nfsLabel_, Text(french, L"NFS root", L"Racine NFS"));
        SetWindowTextW(start_, Text(french, L"Start", L"D\u00e9marrer"));
        SetWindowTextW(stop_, Text(french, L"Stop", L"Arr\u00eater"));

        const auto biosSelection = SendMessageW(biosCombo_, CB_GETCURSEL, 0, 0);
        SendMessageW(biosCombo_, CB_RESETCONTENT, 0, 0);
        for (const auto* label :
             { Text(french, L"UNDI (BIOS driver)", L"UNDI (pilote du BIOS)"),
               Text(
                   french, L"Native 32-bit iPXE (older PCs)", L"iPXE natif 32 bits (anciens PC)") })
        {
            SendMessageW(biosCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendMessageW(biosCombo_, CB_SETCURSEL, biosSelection, 0);

        const auto profileSelection = SendMessageW(profileCombo_, CB_GETCURSEL, 0, 0);
        SendMessageW(profileCombo_, CB_RESETCONTENT, 0, 0);
        for (const auto* label :
             { Text(french, L"ISO / IMG image", L"Image ISO / IMG"),
               L"FreeBSD (BIOS, NFS)",
               Text(french,
                    L"NetBSD (BIOS, TFTP installation)",
                    L"NetBSD (BIOS, installation TFTP)"),
               Text(french, L"ReactOS (BIOS, LiveCD in RAM)", L"ReactOS (BIOS, LiveCD en RAM)"),
               Text(french, L"Windows x64 installation (ISO)", L"Installation Windows x64 (ISO)") })
        {
            SendMessageW(profileCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendMessageW(profileCombo_, CB_SETCURSEL, profileSelection, 0);
    }

    void App::Start()
    {
        const auto selected = SendMessageW(adapterCombo_, CB_GETCURSEL, 0, 0);
        if (selected < 0 || static_cast<size_t>(selected) >= adapters_.size())
        {
            return;
        }
        wchar_t nfsRoot[256]{};
        GetWindowTextW(nfsEdit_, nfsRoot, _countof(nfsRoot));
        if (server_.Start(window_,
                          adapters_[selected],
                          Checked(imageLabel_) ? image_ : std::wstring{},
                          Checked(publicCheck_) ? publicFolder_ : std::wstring{},
                          SendMessageW(biosCombo_, CB_GETCURSEL, 0, 0) == 1,
                          Profile(),
                          nfsRoot,
                          French()))
        {
            Running(true);
        }
    }

    void App::Running(bool running)
    {
        EnableWindow(adapterCombo_, !running && !adapters_.empty());
        EnableWindow(languageCombo_, !running);
        const bool pxe     = Checked(imageLabel_);
        const bool publish = Checked(publicCheck_);
        EnableWindow(imageLabel_, !running);
        EnableWindow(imageEdit_, !running && pxe);
        EnableWindow(choose_, !running && pxe);
        EnableWindow(biosCombo_, !running && pxe);
        EnableWindow(profileCombo_, !running && pxe);
        EnableWindow(nfsEdit_, !running && pxe && Profile() == BootProfile::freeBsd);
        EnableWindow(publicCheck_, !running);
        EnableWindow(publicEdit_, !running && publish);
        EnableWindow(folder_, !running && publish);
        EnableWindow(refresh_, !running);
        EnableWindow(start_,
                     !running && !adapters_.empty() && (pxe || publish) && (!pxe || !image_.empty())
                         && (!publish || !publicFolder_.empty()));
        EnableWindow(stop_, running);
        if (running)
        {
            SetFocus(stop_);
        }
    }

    void App::Append(const std::wstring& message)
    {
        SYSTEMTIME time{};
        GetLocalTime(&time);
        wchar_t stamp[20]{};
        swprintf_s(stamp, L"[%02u:%02u:%02u] ", time.wHour, time.wMinute, time.wSecond);
        const std::wstring line   = stamp + message + L"\r\n";
        const int          length = GetWindowTextLengthW(log_);
        if (length > 200000)
        {
            const auto cut = SendMessageW(log_, EM_LINEINDEX, 500, 0);
            if (cut > 0)
            {
                SendMessageW(log_, EM_SETSEL, 0, cut);
                SendMessageW(log_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
            }
        }

        const int end = GetWindowTextLengthW(log_);
        SendMessageW(log_, EM_SETSEL, static_cast<WPARAM>(end), end);
        SendMessageW(log_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line.c_str()));
        SendMessageW(log_, EM_SCROLLCARET, 0, 0);
    }

    LRESULT App::Message(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
            case WM_CREATE:
                window_        = window;
                dpi_           = GetDpiForWindow(window);
                font_       = CreateFontW(-MulDiv(10, dpi_, 72),
                                    0,
                                    0,
                                    0,
                                    FW_NORMAL,
                                    FALSE,
                                    FALSE,
                                    FALSE,
                                    DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH,
                                    L"Segoe UI");
                languageLabel_ = Control(L"STATIC", L"Language", 0);
                languageCombo_ =
                    Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 0, languageId);
                SendMessageW(languageCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
                SendMessageW(
                    languageCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Français"));
                SendMessageW(languageCombo_, CB_SETCURSEL, 0, 0);
                imageLabel_ = Control(L"BUTTON", L"PXE", WS_TABSTOP | BS_AUTOCHECKBOX, 0, pxeId);
                imageEdit_  = Control(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
                choose_     = Control(L"BUTTON", L"Browse...", WS_TABSTOP, 0, chooseId);
                adapterLabel_ = Control(L"STATIC", L"Adapter", 0);
                adapterCombo_ =
                    Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP);
                refresh_ = Control(L"BUTTON", L"Refresh", WS_TABSTOP, 0, refreshId);
                publicCheck_ =
                    Control(L"BUTTON", L"Public HTTP", WS_TABSTOP | BS_AUTOCHECKBOX, 0, publicId);
                publicEdit_ = Control(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
                folder_     = Control(L"BUTTON", L"Folder...", WS_TABSTOP, 0, folderId);
                biosLabel_  = Control(L"STATIC", L"BIOS loader", 0);
                biosCombo_  = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP);
                SendMessageW(
                    biosCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"UNDI (BIOS driver)"));
                SendMessageW(biosCombo_,
                             CB_ADDSTRING,
                             0,
                             reinterpret_cast<LPARAM>(L"Native 32-bit iPXE (older PCs)"));
                SendMessageW(biosCombo_, CB_SETCURSEL, 0, 0);
                profileLabel_ = Control(L"STATIC", L"PXE profile", 0);
                profileCombo_ =
                    Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 0, profileId);
                for (const auto* label : { L"ISO / IMG image",
                                           L"FreeBSD (BIOS, NFS)",
                                           L"NetBSD (BIOS, TFTP installation)",
                                           L"ReactOS (BIOS, LiveCD in RAM)",
                                           L"Windows x64 installation (ISO)" })
                {
                    SendMessageW(profileCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
                }
                SendMessageW(profileCombo_, CB_SETCURSEL, 0, 0);
                nfsLabel_ = Control(L"STATIC", L"NFS root", 0);
                nfsEdit_  = Control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
                SendMessageW(nfsEdit_, EM_SETLIMITTEXT, 255, 0);
                SendMessageW(nfsEdit_,
                             EM_SETCUEBANNER,
                             FALSE,
                             reinterpret_cast<LPARAM>(L"192.168.50.2:/export/freebsd"));
                start_ = Control(L"BUTTON", L"Start", WS_TABSTOP, 0, startId);
                stop_  = Control(L"BUTTON", L"Stop", WS_TABSTOP, 0, stopId);
                log_ =
                    Control(L"EDIT",
                            L"",
                            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP,
                            WS_EX_CLIENTEDGE);
                if (!languageLabel_ || !languageCombo_ || !imageLabel_ || !imageEdit_ || !choose_
                    || !adapterLabel_ || !adapterCombo_ || !refresh_ || !publicCheck_
                    || !publicEdit_ || !folder_ || !profileLabel_ || !profileCombo_ || !nfsLabel_
                    || !nfsEdit_ || !biosLabel_ || !biosCombo_ || !start_ || !stop_ || !log_)
                {
                    return -1;
                }
                SendMessageW(imageLabel_, BM_SETCHECK, BST_CHECKED, 0);
                SendMessageW(log_, EM_SETLIMITTEXT, 250000, 0);
                Append(L"Connect the PXE client to an isolated network with no other DHCP server.");
                Refresh();
                return 0;
            case WM_SIZE:
                Layout(LOWORD(lParam), HIWORD(lParam));
                return 0;
            case WM_GETMINMAXINFO:
            {
                auto& info          = *reinterpret_cast<MINMAXINFO*>(lParam);
                info.ptMinTrackSize = { MulDiv(475, dpi_, 96), MulDiv(450 + 36, dpi_, 96) };
                return 0;
            }
            case WM_COMMAND:
                switch (LOWORD(wParam))
                {
                    case languageId:
                        if (HIWORD(wParam) == CBN_SELCHANGE)
                        {
                            SetLanguage(French());
                        }
                        return 0;
                    case chooseId:
                        Pick();
                        return 0;
                    case folderId:
                        PickFolder();
                        return 0;
                    case profileId:
                        if (HIWORD(wParam) == CBN_SELCHANGE)
                        {
                            image_.clear();
                            SetWindowTextW(imageEdit_, L"");
                            Running(false);
                        }
                        return 0;
                    case pxeId:
                    case publicId:
                        Running(false);
                        return 0;
                    case refreshId:
                        Refresh();
                        return 0;
                    case startId:
                        Start();
                        return 0;
                    case stopId:
                        server_.Stop();
                        Running(false);
                        PostMessageW(window_, logMessage, 1, 0);
                        SetFocus(start_);
                        return 0;
                }
                break;
            case logMessage:
                if (wParam == 1)
                {
                    Append(Text(French(), L"Server stopped.", L"Serveur arr\u00eat\u00e9."));
                }
                else
                {
                    const std::unique_ptr<std::wstring> line(
                        reinterpret_cast<std::wstring*>(lParam));
                    Append(*line);
                }
                return 0;
            case WM_DESTROY:
            {
                server_.Stop();
                MSG pending{};
                while (PeekMessageW(&pending, window_, logMessage, logMessage, PM_REMOVE))
                {
                    delete reinterpret_cast<std::wstring*>(pending.lParam);
                }
                DeleteObject(font_);
                PostQuitMessage(0);
                return 0;
            }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(
                window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return app ? app->Message(window, message, wParam, lParam)
                   : DefWindowProcW(window, message, wParam, lParam);
    }

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    WSADATA sockets{};
    if (WSAStartup(MAKEWORD(2, 2), &sockets))
    {
        MessageBoxW(nullptr, L"Unable to initialize Winsock.", L"GaspardPXE", MB_OK | MB_ICONERROR);
        return 1;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    App       app;
    WNDCLASSW type{};
    type.lpfnWndProc   = WindowProc;
    type.hInstance     = instance;
    type.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    type.lpszClassName = L"GaspardPXE";
    const UINT dpi     = GetDpiForSystem();
    HWND       window  = nullptr;
    if (RegisterClassW(&type))
    {
        window = CreateWindowExW(WS_EX_CONTROLPARENT,
                                 type.lpszClassName,
                                 L"GaspardPXE",
                                 WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT,
                                 CW_USEDEFAULT,
                                 MulDiv(710, dpi, 96),
                                 MulDiv(571, dpi, 96),
                                 nullptr,
                                 nullptr,
                                 instance,
                                 &app);
    }
    if (!window)
    {
        MessageBoxW(nullptr, L"Unable to create the window.", L"GaspardPXE", MB_OK | MB_ICONERROR);
        WSACleanup();
        return 1;
    }

    ShowWindow(window, show);
    MSG  message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
    {
        if (!IsDialogMessageW(window, &message))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    WSACleanup();
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
