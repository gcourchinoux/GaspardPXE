#include "pxe.h"

#include <mswsock.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string_view>
#include <vector>

namespace
{

    const wchar_t* Text(bool french, const wchar_t* english, const wchar_t* frenchText)
    {
        return french ? frenchText : english;
    }

    constexpr unsigned httpPort           = 8080;
    constexpr unsigned leaseSeconds       = 3600;
    constexpr char     biosName[]         = "undionly.kpxe";
    constexpr char     nativeBiosName[]   = "ipxe-i386.pxe";
    constexpr char     uefiName[]         = "snponly.efi";
    constexpr char     netBsdKernelName[] = "netbsd-INSTALL.gz";
    constexpr char     reactOsImageName[] = "reactos-live.iso";
    const std::string  pxeLinuxConfig =
        "DEFAULT reactos\nPROMPT 0\nLABEL reactos\n"
        "  COM32 chain.c32\n  APPEND file=freeldr.sys seg=0x0F80 keeppxe\n";
    const std::string freeLoaderConfig =
        "[FREELOADER]\nDefaultOS=ReactOS\nTimeOut=0\n"
        "[Operating Systems]\nReactOS=\"ReactOS LiveCD\"\n"
        "[ReactOS]\nBootType=Windows2003\nSystemPath=ramdisk(0)\\reactos\n"
        "Options=/MININT /RDPATH=net(0)\\reactos-live.iso /RDEXPORTASCD\n";
    const std::string netBsdBootConfig =
        "timeout=0\nmenu=Installer NetBSD:boot tftp:netbsd-INSTALL.gz\n";

    sockaddr_in Endpoint(ULONG address, unsigned port)
    {
        sockaddr_in endpoint{};
        endpoint.sin_family      = AF_INET;
        endpoint.sin_addr.s_addr = address;
        endpoint.sin_port        = htons(static_cast<u_short>(port));
        return endpoint;
    }

    std::string Address(ULONG address)
    {
        char buffer[INET_ADDRSTRLEN]{};
        InetNtopA(AF_INET, &address, buffer, sizeof(buffer));
        return buffer;
    }

    struct CloseFile
    {
        void operator()(void* file) const
        {
            CloseHandle(file);
        }
    };

    using File = std::unique_ptr<void, CloseFile>;

    File OpenFile(const std::wstring& path, DWORD flags)
    {
        HANDLE handle = CreateFileW(
            path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, flags, nullptr);
        return File(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
    }

    std::wstring FinalPath(HANDLE file)
    {
        const auto length = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED);
        if (!length)
            return {};
        std::wstring path(length, L'\0');
        const auto   written =
            GetFinalPathNameByHandleW(file, path.data(), length, FILE_NAME_NORMALIZED);
        if (!written || written >= length)
            return {};
        path.resize(written);
        return path;
    }

    File PublicFile(const std::wstring& root, std::string_view path)
    {
        constexpr std::string_view prefix = "/public/";
        if (root.empty() || !path.starts_with(prefix))
            return {};
        path.remove_prefix(prefix.size());
        if (path.empty())
            return {};

        std::wstring filename = root;
        for (size_t start = 0; start < path.size();)
        {
            const auto slash   = path.find('/', start);
            const auto segment = path.substr(start, slash == path.npos ? path.npos : slash - start);
            std::string decoded;
            for (size_t i = 0; i < segment.size(); ++i)
            {
                unsigned char c = segment[i];
                if (c == '%')
                {
                    if (segment.size() - i < 3)
                        return {};
                    const auto* first  = segment.data() + i + 1;
                    const auto* last   = first + 2;
                    unsigned    byte   = 0;
                    const auto  escape = std::from_chars(first, last, byte, 16);
                    if (escape.ec != std::errc{} || escape.ptr != last)
                        return {};
                    c = static_cast<unsigned char>(byte);
                    i += 2;
                }
                if (c < 32 || std::string_view("/\\:\"<>|?*").find(c) != path.npos)
                    return {};
                decoded.push_back(static_cast<char>(c));
            }
            if (decoded.empty() || decoded.back() == '.' || decoded.back() == ' ')
                return {};
            const int size = MultiByteToWideChar(CP_UTF8,
                                                 MB_ERR_INVALID_CHARS,
                                                 decoded.data(),
                                                 static_cast<int>(decoded.size()),
                                                 nullptr,
                                                 0);
            if (!size)
                return {};
            const auto offset = filename.size();
            filename.resize(offset + size);
            if (!MultiByteToWideChar(CP_UTF8,
                                     MB_ERR_INVALID_CHARS,
                                     decoded.data(),
                                     static_cast<int>(decoded.size()),
                                     filename.data() + offset,
                                     size))
                return {};
            if (slash == path.npos)
                break;
            filename.push_back(L'\\');
            start = slash + 1;
        }

        auto file = OpenFile(filename, FILE_FLAG_SEQUENTIAL_SCAN);
        if (!file || GetFileType(file.get()) != FILE_TYPE_DISK
            || !FinalPath(file.get()).starts_with(root))
            return {};
        return file;
    }

    bool Readable(SOCKET socket, long milliseconds)
    {
        fd_set sockets;
        FD_ZERO(&sockets);
        FD_SET(socket, &sockets);
        timeval timeout{ milliseconds / 1000, (milliseconds % 1000) * 1000 };
        return select(0, &sockets, nullptr, nullptr, &timeout) > 0;
    }

    SOCKET Bind(ULONG address, unsigned port, int type)
    {
        SOCKET socket = ::socket(AF_INET, type, 0);
        if (socket == INVALID_SOCKET)
        {
            return socket;
        }
        const BOOL enabled  = TRUE;
        const auto endpoint = Endpoint(address, port);
        if (setsockopt(socket,
                       SOL_SOCKET,
                       SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&enabled),
                       sizeof(enabled))
            || bind(socket, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)))
        {
            const int error = WSAGetLastError();
            closesocket(socket);
            WSASetLastError(error);
            return INVALID_SOCKET;
        }
        return socket;
    }

    std::string ReadAsset(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    }

    bool Send(SOCKET socket, std::string_view bytes)
    {
        while (!bytes.empty())
        {
            const int sent = send(socket, bytes.data(), static_cast<int>(bytes.size()), 0);
            if (sent <= 0)
            {
                return false;
            }
            bytes.remove_prefix(sent);
        }
        return true;
    }

    void Option(std::vector<char>& packet, char code, const void* value, size_t size)
    {
        const auto* bytes = static_cast<const char*>(value);
        packet.push_back(code);
        packet.push_back(static_cast<char>(size));
        packet.insert(packet.end(), bytes, bytes + size);
    }

    std::string_view Trim(std::string_view value)
    {
        const auto start = value.find_first_not_of(" \t");
        if (start == value.npos)
        {
            return {};
        }
        return value.substr(start, value.find_last_not_of(" \t") - start + 1);
    }

    bool Number(std::string_view value, unsigned long long& result)
    {
        if (value.empty())
        {
            return false;
        }
        const auto end    = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, result);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    }

    bool Range(std::string_view    value,
               unsigned long long  size,
               unsigned long long& first,
               unsigned long long& last)
    {
        if (!value.starts_with("bytes=") || !size)
        {
            return false;
        }
        value.remove_prefix(6);
        const auto dash = value.find('-');
        if (dash == value.npos)
        {
            return false;
        }
        const auto start = value.substr(0, dash);
        const auto end   = value.substr(dash + 1);
        if (start.empty())
        {
            unsigned long long suffix;
            if (!Number(end, suffix) || !suffix)
            {
                return false;
            }
            first = size - std::min(suffix, size);
            return true;
        }
        if (!Number(start, first) || first >= size)
        {
            return false;
        }
        if (!end.empty())
        {
            unsigned long long requestedEnd;
            if (!Number(end, requestedEnd) || requestedEnd < first)
            {
                return false;
            }
            last = std::min(last, requestedEnd);
        }
        return true;
    }

}  // namespace

Server::~Server()
{
    Stop();
}

void Server::Log(const std::wstring& message) const
{
    auto line = std::make_unique<std::wstring>(message);
    if (PostMessageW(window_, logMessage, 0, reinterpret_cast<LPARAM>(line.get())))
    {
        line.release();
    }
}

bool Server::Start(HWND                window,
                   const Adapter&      adapter,
                   const std::wstring& image,
                   const std::wstring& publicFolder,
                   bool                nativeBios,
                   BootProfile         profile,
                   const std::wstring& nfsRoot,
                   bool                french)
{
    window_         = window;
    adapter_        = adapter;
    french_         = french;
    const auto fail = [this](const std::wstring& message)
    {
        Log(message);
        Stop();
        return false;
    };

    if (image.empty() && publicFolder.empty())
    {
        return fail(Text(french_,
                         L"Enable PXE or public HTTP sharing.",
                         L"Activez PXE ou le partage HTTP public."));
    }
    publicRoot_.clear();
    if (!publicFolder.empty())
    {
        const auto                 directory = OpenFile(publicFolder, FILE_FLAG_BACKUP_SEMANTICS);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!directory || !GetFileInformationByHandle(directory.get(), &info)
            || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            return fail(Text(french_,
                             L"Unable to open the public folder.",
                             L"Impossible d'ouvrir le dossier public."));
        }
        publicRoot_ = FinalPath(directory.get());
        if (publicRoot_.empty())
        {
            return fail(Text(french_,
                             L"Unable to locate the public folder.",
                             L"Impossible de localiser le dossier public."));
        }
        if (publicRoot_.back() != L'\\')
            publicRoot_.push_back(L'\\');
    }

    baseUrl_ = "http://" + Address(adapter.address) + ":" + std::to_string(httpPort);
    imageUrl_.clear();
    bootScript_.clear();
    nfsRoot_.clear();
    nfsAddress_ = INADDR_ANY;
    netBsdKernel_.clear();
    pxeLinux_.clear();
    chainModule_.clear();
    freeLoader_.clear();
    profile_ = profile;
    if (!image.empty())
    {
        const ULONG local = ntohl(adapter.address);
        const ULONG mask  = 0xffffffffUL << (32 - adapter.prefix);
        if ((local & ~mask) == 0 || (local & ~mask) == ~mask)
        {
            return fail(Text(french_,
                             L"This IPv4 address cannot be used as a server address.",
                             L"Adresse IPv4 inutilisable comme adresse serveur."));
        }
        wchar_t     executable[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
        if (!length || length == _countof(executable))
        {
            return fail(Text(french_,
                             L"Unable to locate the application folder.",
                             L"Impossible de localiser le dossier de l'application."));
        }
        const auto assetDirectory = std::filesystem::path(executable).parent_path() / L"ipxe";
        biosName_                 = nativeBios ? nativeBiosName : biosName;
        bios_                     = ReadAsset(assetDirectory / biosName_);
        uefi_                     = ReadAsset(assetDirectory / uefiName);
        if (bios_.empty() || uefi_.empty())
        {
            return fail(
                Text(french_,
                     L"iPXE loaders are missing. Run nmake ipxe in the project folder.",
                     L"Chargeurs iPXE absents. Lancez nmake ipxe dans le dossier du projet."));
        }

        image_ = CreateFileW(image.c_str(),
                             GENERIC_READ,
                             FILE_SHARE_READ,
                             nullptr,
                             OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN,
                             nullptr);
        LARGE_INTEGER size{};
        if (image_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(image_, &size) || size.QuadPart <= 0)
        {
            return fail(Text(french_,
                             L"Unable to read the image or the image is empty.",
                             L"Impossible de lire l'image ou image vide."));
        }
        imageSize_ = size.QuadPart;
        if (profile == BootProfile::windowsSetup)
        {
            if (!ReadWindowsMedia(image_, imageSize_, windowsMedia_))
                return fail(
                    Text(french_,
                         L"Incompatible Windows UDF ISO. Check sources\\boot.wim and "
                         L"sources\\install.wim or install.esd.",
                         L"ISO Windows UDF incompatible. V\u00e9rifiez sources\\boot.wim et "
                         L"sources\\install.wim ou install.esd."));
            wimboot_     = ReadAsset(assetDirectory / "wimboot");
            winpeClient_ = ReadAsset(assetDirectory / "winpe-client.exe");
            if (wimboot_.empty() || winpeClient_.empty())
                return fail(Text(french_,
                                 L"Windows loader is missing. Run nmake and nmake ipxe.",
                                 L"Chargeur Windows absent. Lancez nmake puis nmake ipxe."));

            const auto url     = baseUrl_ + "/windows/";
            const auto install = windowsMedia_.esd ? "install.esd" : "install.wim";
            winpeStartup_ = "[LaunchApps]\r\n"
                            "%SYSTEMROOT%\\System32\\cmd.exe, /k wpeinit && "
                            "%SYSTEMROOT%\\System32\\winpe-client.exe "
                            + url + install + " " + std::to_string(windowsMedia_.install.size) + "\r\n";
            bootScript_ = "#!ipxe\ncpuid --ext 29 || exit\n"
                          "kernel " + url + "wimboot\n"
                          "initrd " + url + "winpeshl.ini winpeshl.ini\n"
                          "initrd " + url + "winpe-client.exe winpe-client.exe\n"
                          "initrd " + url + "boot.wim boot.wim\nboot\n";
            Log(std::wstring(
                    Text(french_,
                         L"Windows x64 installation, WinPE via wimboot. Install image: ",
                         L"Installation Windows x64, WinPE via wimboot. Image d'installation : "))
                + std::to_wstring(windowsMedia_.install.size)
                + Text(french_, L" bytes.", L" octets."));
        }
        else if (profile == BootProfile::image)
        {
            imageUrl_   = _wcsicmp(std::filesystem::path(image).extension().c_str(), L".iso") == 0
                              ? "/image.iso"
                              : "/image.img";
            bootScript_ = "#!ipxe\nsanboot " + baseUrl_ + imageUrl_ + "\n";
        }
        else if (profile == BootProfile::reactOs)
        {
            pxeLinux_    = ReadAsset(assetDirectory / "pxelinux.0");
            chainModule_ = ReadAsset(assetDirectory / "chain.c32");
            if (pxeLinux_.empty() || chainModule_.empty())
            {
                return fail(Text(french_,
                                 L"ReactOS loaders are missing. Run nmake reactos.",
                                 L"Chargeurs ReactOS absents. Lancez nmake reactos."));
            }
            const auto folder = std::filesystem::path(image).parent_path();
            freeLoader_       = ReadAsset(folder / L"freeldr.sys");
            if (freeLoader_.empty())
            {
                freeLoader_ = ReadAsset(folder / L"setupldr.sys");
            }
            if (freeLoader_.empty())
            {
                return fail(Text(french_,
                                 L"Place freeldr.sys (or setupldr.sys) from the LiveCD next to "
                                 L"the ISO.",
                                 L"Placez freeldr.sys (ou setupldr.sys) du LiveCD \u00e0 "
                                 L"c\u00f4t\u00e9 de l'ISO."));
            }
            if (imageSize_ > MAXDWORD)
            {
                return fail(Text(french_,
                                 L"The ReactOS ISO is too large for FreeLoader.",
                                 L"L'ISO ReactOS est trop grande pour FreeLoader."));
            }
            const auto serverIp = Address(adapter.address);
            bootScript_         = "#!ipxe\niseq ${platform} pcbios || exit\nset netX/next-server "
                          + serverIp + "\nset netX/filename pxelinux.0\nchain tftp://" + serverIp
                          + "/pxelinux.0\n";
        }
        else
        {
            imageUrl_ =
                profile == BootProfile::freeBsd ? "/freebsd/pxeboot" : "/netbsd/pxeboot_ia32.bin";
            bootScript_ =
                "#!ipxe\niseq ${platform} pcbios || exit\nchain " + baseUrl_ + imageUrl_ + "\n";
            if (profile == BootProfile::freeBsd)
            {
                const auto delimiter = nfsRoot.find(L":/");
                IN_ADDR    nfsServer{};
                if (delimiter == nfsRoot.npos || nfsRoot.size() > 255
                    || InetPtonW(AF_INET, nfsRoot.substr(0, delimiter).c_str(), &nfsServer) != 1
                    || !std::all_of(nfsRoot.begin(),
                                    nfsRoot.end(),
                                    [](wchar_t c)
                                    {
                                        return c >= 32 && c <= 126;
                                    }))
                {
                    return fail(Text(french_,
                                     L"Enter a FreeBSD NFS root in IPv4:/path format.",
                                     L"Indiquez une racine NFS FreeBSD au format IPv4:/chemin."));
                }
                nfsAddress_ = nfsServer.s_addr;
                nfsRoot_.resize(nfsRoot.size());
                std::transform(nfsRoot.begin(),
                               nfsRoot.end(),
                               nfsRoot_.begin(),
                               [](wchar_t c)
                               {
                                   return static_cast<char>(c);
                               });
            }
            else
            {
                netBsdKernel_ =
                    ReadAsset(std::filesystem::path(image).parent_path() / netBsdKernelName);
                if (netBsdKernel_.empty())
                {
                    return fail(Text(french_,
                                     L"Place netbsd-INSTALL.gz in the same folder as "
                                     L"pxeboot_ia32.bin.",
                                     L"Placez netbsd-INSTALL.gz dans le m\u00eame dossier que "
                                     L"pxeboot_ia32.bin."));
                }
            }
        }
        dhcp_ = Bind(adapter.address, 67, SOCK_DGRAM);
        if (dhcp_ == INVALID_SOCKET)
        {
            const int  error = WSAGetLastError();
            const auto detail =
                error == WSAEADDRINUSE
                    ? Text(french_,
                           L" Another local service is using UDP 67 on this interface.",
                           L" Un autre service local utilise déjà UDP 67 sur cette interface.")
                    : L"";
            return fail(std::wstring(Text(
                            french_, L"DHCP UDP 67 unavailable (", L"DHCP UDP 67 indisponible ("))
                        + std::to_wstring(error) + L")." + detail);
        }
        const DWORD enabled = 1;
        if (setsockopt(dhcp_,
                       IPPROTO_IP,
                       IP_PKTINFO,
                       reinterpret_cast<const char*>(&enabled),
                       sizeof(enabled))
            || setsockopt(dhcp_,
                          SOL_SOCKET,
                          SO_BROADCAST,
                          reinterpret_cast<const char*>(&enabled),
                          sizeof(enabled)))
        {
            return fail(std::wstring(Text(french_,
                                          L"Unable to configure DHCP listening (",
                                          L"Impossible de configurer l'écoute DHCP ("))
                        + std::to_wstring(WSAGetLastError()) + L").");
        }
        tftp_ = Bind(adapter.address, 69, SOCK_DGRAM);
        if (tftp_ == INVALID_SOCKET)
        {
            return fail(std::wstring(Text(
                            french_, L"TFTP UDP 69 unavailable (", L"TFTP UDP 69 indisponible ("))
                        + std::to_wstring(WSAGetLastError()) + L").");
        }
    }
    http_ = Bind(adapter.address, httpPort, SOCK_STREAM);
    if (http_ == INVALID_SOCKET || listen(http_, SOMAXCONN))
    {
        return fail(std::wstring(Text(
                        french_, L"HTTP TCP 8080 unavailable (", L"HTTP TCP 8080 indisponible ("))
                    + std::to_wstring(WSAGetLastError()) + L").");
    }

    stopping_ = false;
    try
    {
        if (!image.empty())
        {
            dhcpThread_ = std::thread(&Server::Dhcp, this);
            tftpThread_ = std::thread(&Server::Tftp, this);
        }
        httpThread_ = std::thread(&Server::Http, this);
    }
    catch (const std::system_error&)
    {
        return fail(Text(french_,
                         L"Unable to start server threads.",
                         L"Impossible de lancer les threads du serveur."));
    }
    Log(std::wstring(Text(french_, L"Server running on ", L"Serveur actif sur ")) + adapter.name
        + L" (" + std::wstring(baseUrl_.begin(), baseUrl_.end()) + L").");
    if (!nfsRoot_.empty())
    {
        Log(std::wstring(
                Text(french_, L"FreeBSD profile, NFS root ", L"Profil FreeBSD, racine NFS "))
            + std::wstring(nfsRoot_.begin(), nfsRoot_.end()));
    }
    else if (!netBsdKernel_.empty())
    {
        Log(Text(french_,
                 L"NetBSD profile, netbsd-INSTALL.gz kernel via TFTP.",
                 L"Profil NetBSD, noyau netbsd-INSTALL.gz via TFTP."));
    }
    if (!publicRoot_.empty())
    {
        Log(std::wstring(Text(french_, L"Public HTTP folder: ", L"Dossier public HTTP : "))
            + std::wstring(baseUrl_.begin(), baseUrl_.end()) + L"/public/");
    }
    return true;
}

void Server::Stop()
{
    stopping_ = true;
    for (auto* worker : { &dhcpThread_, &tftpThread_, &httpThread_ })
    {
        if (worker->joinable())
        {
            worker->join();
        }
    }
    for (auto* socket : { &dhcp_, &tftp_, &http_ })
    {
        if (*socket != INVALID_SOCKET)
        {
            closesocket(*socket);
            *socket = INVALID_SOCKET;
        }
    }
    if (image_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(image_);
        image_ = INVALID_HANDLE_VALUE;
    }
    windowsMedia_ = {};
    wimboot_.clear();
    winpeClient_.clear();
    winpeStartup_.clear();
}

void Server::Dhcp()
{
    LPFN_WSARECVMSG receive  = nullptr;
    GUID            function = WSAID_WSARECVMSG;
    DWORD           size     = 0;
    if (WSAIoctl(dhcp_,
                 SIO_GET_EXTENSION_FUNCTION_POINTER,
                 &function,
                 sizeof(function),
                 &receive,
                 sizeof(receive),
                 &size,
                 nullptr,
                 nullptr))
    {
        Log(Text(french_,
                 L"Unable to read the DHCP receiving interface.",
                 L"Impossible de lire l'interface de reception DHCP."));
        return;
    }

    struct Lease
    {
        std::string client;
        ULONG       address;
        ULONGLONG   expires;
    };

    std::vector<Lease> leases;
    const ULONG        mask      = 0xffffffffUL << (32 - adapter_.prefix);
    const ULONG        local     = ntohl(adapter_.address);
    const ULONG        network   = local & mask;
    const ULONG        broadcast = network | ~mask;
    const ULONG        subnet    = htonl(mask);
    const ULONG        duration  = htonl(leaseSeconds);
    const auto         serverIp  = Address(adapter_.address);
    const auto         script    = baseUrl_ + "/boot.ipxe";

    while (!stopping_)
    {
        if (!Readable(dhcp_, 100))
        {
            continue;
        }
        std::array<char, 1500>   bytes{};
        alignas(WSACMSGHDR) char control[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))]{};
        sockaddr_in              source{};
        WSABUF                   buffer{ static_cast<ULONG>(bytes.size()), bytes.data() };
        WSAMSG                   message{ reinterpret_cast<sockaddr*>(&source),
                        sizeof(source),
                        &buffer,
                        1,
                                          { sizeof(control), control },
                        0 };
        DWORD                    received = 0;
        if (receive(dhcp_, &message, &received, nullptr, nullptr) || received < 240 || bytes[0] != 1
            || bytes[1] != 1 || bytes[2] != 6 || std::memcmp(bytes.data() + 24, "\0\0\0\0", 4)
            || std::memcmp(bytes.data() + 236, "\x63\x82\x53\x63", 4))
        {
            continue;
        }
        bool selected = false;
        for (auto* header = WSA_CMSG_FIRSTHDR(&message); header;
             header       = WSA_CMSG_NXTHDR(&message, header))
        {
            if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_PKTINFO
                && header->cmsg_len >= WSA_CMSG_LEN(sizeof(IN_PKTINFO)))
            {
                const auto* info = reinterpret_cast<const IN_PKTINFO*>(WSA_CMSG_DATA(header));
                selected         = info->ipi_ifindex == adapter_.index;
            }
        }
        if (!selected)
        {
            continue;
        }

        std::array<std::string_view, 256> options{};
        bool                              valid = false;
        for (size_t pos = 240; pos < received;)
        {
            const auto code = static_cast<unsigned char>(bytes[pos++]);
            if (code == 255)
            {
                valid = true;
                break;
            }
            if (code == 0)
            {
                continue;
            }
            if (pos == received)
            {
                break;
            }
            const auto length = static_cast<unsigned char>(bytes[pos++]);
            if (length > received - pos)
            {
                break;
            }
            options[code] = { bytes.data() + pos, length };
            pos += length;
        }
        const bool ipxe = options[77] == "iPXE"
                          || options[77]
                                 == "\x04"
                                    "iPXE";
        const auto userClass = options[77];
        const bool freeBsd   = profile_ == BootProfile::freeBsd
                             && (userClass == "FreeBSD"
                                 || userClass
                                        == "\x07"
                                           "FreeBSD");
        const bool netBsd =
            profile_ == BootProfile::netBsd
            && (options[60] == "NetBSD:i386:libsa" || options[60] == "NetBSD:amd64:libsa");
        const bool networkOnly = !ipxe && !freeBsd && !netBsd && !options[60].starts_with("PXEClient");
        if (!valid || options[53].size() != 1 || (networkOnly && profile_ != BootProfile::windowsSetup))
        {
            continue;
        }
        const char request = options[53][0];
        if ((request != 1 && request != 3)
            || (!options[54].empty()
                && (options[54].size() != 4
                    || std::memcmp(options[54].data(), &adapter_.address, 4))))
        {
            continue;
        }

        std::string_view boot = biosName_;
        if (networkOnly)
        {
            // WinPE requests a regular DHCP lease after the PXE firmware has stopped.
            boot = {};
        }
        else if (ipxe)
        {
            boot = script;
        }
        else if (netBsd)
        {
            const std::string_view requestedFile(bytes.data() + 108, 128);
            boot = requestedFile.starts_with(std::string_view("boot.cfg\0", 9))
                       ? "tftp:boot.cfg"
                       : "tftp:netbsd-INSTALL.gz";
        }
        else if (freeBsd)
        {
            boot = "pxeboot";
        }
        else if (!options[93].empty())
        {
            const auto architecture = options[93];
            if (architecture.size() < 2 || architecture[0] != 0)
            {
                continue;
            }
            if (architecture[1] == 7 || architecture[1] == 9)
            {
                if (profile_ != BootProfile::image && profile_ != BootProfile::windowsSetup)
                    continue;
                boot = uefiName;
            }
            else if (architecture[1] != 0)
            {
                continue;
            }
        }

        const auto now = GetTickCount64();
        std::erase_if(leases,
                      [now](const Lease& lease)
                      {
                          return lease.expires <= now;
                      });
        const std::string client(bytes.data() + 28, 6);
        auto              lease = std::find_if(leases.begin(),
                                  leases.end(),
                                  [&client](const Lease& entry)
                                  {
                                      return entry.client == client;
                                  });
        ULONG             requested{};
        if (options[50].size() == 4)
        {
            std::memcpy(&requested, options[50].data(), 4);
        }
        else
        {
            std::memcpy(&requested, bytes.data() + 12, 4);
        }
        const auto available = [this, &leases, network, broadcast, local](ULONG address)
        {
            const ULONG host = ntohl(address);
            return host > network && host < broadcast && host != local && address != nfsAddress_
                   && std::none_of(leases.begin(),
                                   leases.end(),
                                   [address](const Lease& entry)
                                   {
                                       return entry.address == address;
                                   });
        };
        if (lease == leases.end())
        {
            ULONG address = available(requested) ? requested : 0;
            if (!address && request == 1)
            {
                for (ULONG offset = 1; offset <= 254 && network + offset < broadcast; ++offset)
                {
                    const ULONG candidate = htonl(network + offset);
                    if (available(candidate))
                    {
                        address = candidate;
                        break;
                    }
                }
            }
            if (!address)
            {
                continue;
            }
            lease = leases.insert(leases.end(), { client, address, now + 60000 });
        }
        if (request == 3 && requested != lease->address)
        {
            continue;
        }
        if (request == 3)
        {
            lease->expires = now + leaseSeconds * 1000ULL;
        }

        std::vector<char> reply(240);
        std::copy_n(bytes.data(), 12, reply.data());
        reply[0] = 2;
        reply[3] = 0;
        std::memcpy(reply.data() + 16, &lease->address, 4);
        std::memcpy(reply.data() + 20, &adapter_.address, 4);
        std::copy_n(bytes.data() + 28, 16, reply.data() + 28);
        std::copy(boot.begin(), boot.end(), reply.data() + 108);
        std::copy_n(bytes.data() + 236, 4, reply.data() + 236);

        const char response = request == 1 ? 2 : 5;
        Option(reply, 53, &response, 1);
        Option(reply, 54, &adapter_.address, 4);
        Option(reply, 1, &subnet, 4);
        Option(reply, 51, &duration, 4);
        if (!nfsRoot_.empty())
            Option(reply, 17, nfsRoot_.data(), nfsRoot_.size());
        if (!networkOnly)
        {
            Option(reply, 66, serverIp.data(), serverIp.size());
            Option(reply, 67, boot.data(), boot.size());
        }
        reply.push_back(static_cast<char>(255));
        reply.resize(std::max<size_t>(reply.size(), 300));
        ULONG current{};
        std::memcpy(&current, bytes.data() + 12, 4);
        auto destination =
            Endpoint(current && !(bytes[10] & 0x80) ? current : INADDR_BROADCAST, 68);
        alignas(WSACMSGHDR) char outputControl[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))]{};
        WSABUF                   output{ static_cast<ULONG>(reply.size()), reply.data() };
        WSAMSG                   outgoing{ reinterpret_cast<sockaddr*>(&destination),
                         sizeof(destination),
                         &output,
                         1,
                                           { sizeof(outputControl), outputControl },
                         0 };
        auto*                    header = WSA_CMSG_FIRSTHDR(&outgoing);
        header->cmsg_level              = IPPROTO_IP;
        header->cmsg_type               = IP_PKTINFO;
        header->cmsg_len                = WSA_CMSG_LEN(sizeof(IN_PKTINFO));
        IN_PKTINFO info{};
        info.ipi_addr.s_addr = adapter_.address;
        info.ipi_ifindex     = adapter_.index;
        std::memcpy(WSA_CMSG_DATA(header), &info, sizeof(info));
        DWORD sent = 0;
        if (WSASendMsg(dhcp_, &outgoing, 0, &sent, nullptr, nullptr) == SOCKET_ERROR)
        {
            Log(std::wstring(Text(french_, L"DHCP send failed (", L"Envoi DHCP impossible ("))
                + std::to_wstring(WSAGetLastError()) + L").");
        }
        else
        {
            const auto ip = Address(lease->address);
            Log(std::wstring(request == 1 ? L"DHCP OFFER " : L"DHCP ACK ")
                + std::wstring(ip.begin(), ip.end()) + L"  "
                + std::wstring(boot.begin(), boot.end()));
        }
    }
}

void Server::Tftp()
{
    while (!stopping_)
    {
        if (!Readable(tftp_, 100))
        {
            continue;
        }
        char        request[1500]{};
        sockaddr_in client{};
        int         length = sizeof(client);
        const int   count  = recvfrom(
            tftp_, request, sizeof(request), 0, reinterpret_cast<sockaddr*>(&client), &length);
        const ULONG mask = 0xffffffffUL << (32 - adapter_.prefix);
        if (count < 4 || request[0] != 0 || request[1] != 1
            || ((ntohl(client.sin_addr.s_addr) ^ ntohl(adapter_.address)) & mask))
        {
            continue;
        }
        const std::string_view fields(request + 2, count - 2);
        const auto             separator = fields.find('\0');
        if (separator == fields.npos)
        {
            continue;
        }
        auto filename = fields.substr(0, separator);
        if (profile_ == BootProfile::reactOs && filename.starts_with('/'))
        {
            filename.remove_prefix(1);
        }
        const auto                 mode = fields.substr(separator + 1);
        constexpr std::string_view octet("octet\0", 6);
        const std::string*         data =
            filename == biosName_  ? &bios_
                    : filename == uefiName ? &uefi_
                    : profile_ == BootProfile::netBsd && filename == netBsdKernelName ? &netBsdKernel_
                    : profile_ == BootProfile::netBsd && filename == "boot.cfg" ? &netBsdBootConfig
                    : profile_ == BootProfile::reactOs && filename == "pxelinux.0" ? &pxeLinux_
                    : profile_ == BootProfile::reactOs && filename == "pxelinux.cfg/default"
                        ? &pxeLinuxConfig
                    : profile_ == BootProfile::reactOs && filename == "chain.c32"   ? &chainModule_
                    : profile_ == BootProfile::reactOs && filename == "freeldr.sys" ? &freeLoader_
                    : profile_ == BootProfile::reactOs && filename == "freeldr.ini" ? &freeLoaderConfig
                                                                                    : nullptr;
        const bool reactOsIso = profile_ == BootProfile::reactOs && filename == reactOsImageName;
        if ((!data && !reactOsIso) || mode.size() < octet.size()
            || _strnicmp(mode.data(), octet.data(), octet.size()))
        {
            constexpr char error[] = "\0\5\0\1"
                                     "File not found";
            sendto(
                tftp_, error, sizeof(error), 0, reinterpret_cast<const sockaddr*>(&client), length);
            continue;
        }

        const auto       fileSize     = reactOsIso ? imageSize_ : data->size();
        constexpr size_t maxBlockSize = 1468;
        size_t           blockSize    = 512;
        std::string      oack("\0\6", 2);
        auto             options = mode.substr(octet.size());
        while (!options.empty())
        {
            const auto nameEnd = options.find('\0');
            if (nameEnd == options.npos)
                break;
            const auto name = options.substr(0, nameEnd);
            options.remove_prefix(nameEnd + 1);
            const auto valueEnd = options.find('\0');
            if (valueEnd == options.npos)
                break;
            unsigned long long value = 0;
            if (Number(options.substr(0, valueEnd), value))
            {
                if (!_stricmp(name.data(), "tsize") && value == 0)
                {
                    oack.append("tsize", 6);
                    oack.append(std::to_string(fileSize)).push_back('\0');
                }
                else if (!_stricmp(name.data(), "blksize") && value >= 8 && value <= 65464)
                {
                    blockSize =
                        static_cast<size_t>(std::min<unsigned long long>(value, maxBlockSize));
                    oack.append("blksize", 8);
                    oack.append(std::to_string(blockSize)).push_back('\0');
                }
            }
            options.remove_prefix(valueEnd + 1);
        }

        const SOCKET transfer = Bind(adapter_.address, 0, SOCK_DGRAM);
        if (transfer == INVALID_SOCKET)
        {
            Log(Text(french_,
                     L"Unable to open a TFTP transfer port.",
                     L"Impossible d'ouvrir un port de transfert TFTP."));
            continue;
        }
        Log(std::wstring(Text(french_, L"TFTP ", L"TFTP "))
            + std::wstring(filename.begin(), filename.end()) + L" (" + std::to_wstring(fileSize)
            + Text(french_, L" bytes, ", L" octets, blocs de ") + std::to_wstring(blockSize)
            + (french_ ? L")" : L" blocks)"));
        int        clientError = -1;
        const auto exchange    = [&](std::string_view packet, unsigned short block)
        {
            for (int retry = 0; retry < 5 && !stopping_; ++retry)
            {
                if (!Send(transfer, packet))
                    return false;
                const auto deadline = GetTickCount64() + 500;
                while (!stopping_ && GetTickCount64() < deadline)
                {
                    if (!Readable(transfer, 100))
                        continue;
                    unsigned char ack[516]{};
                    const int size = recv(transfer, reinterpret_cast<char*>(ack), sizeof(ack), 0);
                    if (size < 0)
                        return false;
                    if (size < 4 || ack[0] != 0)
                        continue;
                    const int value = (ack[2] << 8) | ack[3];
                    if (ack[1] == 5)
                    {
                        clientError = value;
                        return false;
                    }
                    if (size == 4 && ack[1] == 4 && value == block)
                        return true;
                }
            }
            return false;
        };

        bool delivered = connect(transfer, reinterpret_cast<const sockaddr*>(&client), length) == 0;
        if (delivered && oack.size() > 2)
        {
            delivered = exchange(oack, 0);
        }
        LARGE_INTEGER start{};
        if (delivered && reactOsIso)
        {
            delivered = SetFilePointerEx(image_, start, nullptr, FILE_BEGIN);
        }
        unsigned short block = 1;
        for (size_t offset = 0; delivered && !stopping_; ++block)
        {
            const auto bytes = std::min<unsigned long long>(blockSize, fileSize - offset);
            char       packet[maxBlockSize + 4]{
                0, 3, static_cast<char>(block >> 8), static_cast<char>(block)
            };
            if (reactOsIso)
            {
                DWORD read = 0;
                if (bytes
                    && (!ReadFile(image_, packet + 4, static_cast<DWORD>(bytes), &read, nullptr)
                        || read != bytes))
                {
                    delivered = false;
                    break;
                }
            }
            else
            {
                std::copy_n(data->data() + offset, bytes, packet + 4);
            }
            delivered = exchange({ packet, bytes + 4 }, block);
            offset += bytes;
            if (bytes < blockSize)
                break;
        }
        closesocket(transfer);
        if (!stopping_)
        {
            if (delivered)
            {
                Log(Text(french_,
                         L"TFTP completed, client acknowledged the final block.",
                         L"TFTP termin\u00e9, le client a confirm\u00e9 le dernier bloc."));
            }
            else if (clientError >= 0)
            {
                Log(std::wstring(Text(french_,
                                      L"TFTP: client closed the transfer (code ",
                                      L"TFTP : le client a ferm\u00e9 le transfert (code "))
                    + std::to_wstring(clientError) + L").");
            }
            else
            {
                Log(Text(french_,
                         L"TFTP: transfer interrupted, no client acknowledgement.",
                         L"TFTP : transfert interrompu, aucune confirmation du client."));
            }
        }
    }
}

void Server::Http()
{
    const auto& script = bootScript_;
    while (!stopping_)
    {
        if (!Readable(http_, 100))
        {
            continue;
        }
        const SOCKET client = accept(http_, nullptr, nullptr);
        if (client == INVALID_SOCKET)
        {
            continue;
        }
        const DWORD timeout = 500;
        setsockopt(client,
                   SOL_SOCKET,
                   SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeout),
                   sizeof(timeout));
        setsockopt(client,
                   SOL_SOCKET,
                   SO_SNDTIMEO,
                   reinterpret_cast<const char*>(&timeout),
                   sizeof(timeout));
        std::string headers;
        const auto  deadline = GetTickCount64() + 3000;
        while (!stopping_ && headers.size() < 8192 && GetTickCount64() < deadline
               && headers.find("\r\n\r\n") == headers.npos)
        {
            char      buffer[1024];
            const int count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0)
            {
                break;
            }
            headers.append(buffer, count);
        }

        const auto end = headers.find("\r\n\r\n");
        if (end != headers.npos && !stopping_)
        {
            const auto       firstLine  = std::string_view(headers).substr(0, headers.find("\r\n"));
            const auto       firstSpace = firstLine.find(' ');
            const auto       lastSpace  = firstLine.rfind(' ');
            const auto       method     = firstLine.substr(0, firstSpace);
            const auto       target     = firstSpace < lastSpace
                                              ? firstLine.substr(firstSpace + 1, lastSpace - firstSpace - 1)
                                              : std::string_view{};
            const auto       path       = target.substr(0, target.find('?'));
            const std::string* memory = !script.empty() && path == "/boot.ipxe" ? &script : nullptr;
            ImageFile image;
            if (!imageUrl_.empty() && path == imageUrl_)
                image = {0, imageSize_};
            if (windowsMedia_.boot.size)
            {
                if (path == "/windows/wimboot")
                    memory = &wimboot_;
                else if (path == "/windows/winpeshl.ini")
                    memory = &winpeStartup_;
                else if (path == "/windows/winpe-client.exe")
                    memory = &winpeClient_;
                else if (path == "/windows/boot.wim")
                    image = windowsMedia_.boot;
                else if (path == (windowsMedia_.esd ? "/windows/install.esd" : "/windows/install.wim"))
                    image = windowsMedia_.install;
            }
            std::string_view range;
            bool             hasRange = false;
            for (size_t pos = firstLine.size() + 2; pos < end;)
            {
                const auto line =
                    std::string_view(headers).substr(pos, headers.find("\r\n", pos) - pos);
                if (line.size() >= 6 && !_strnicmp(line.data(), "Range:", 6))
                {
                    range    = Trim(line.substr(6));
                    hasRange = true;
                }
                pos += line.size() + 2;
            }

            File          resource;
            LARGE_INTEGER resourceSize{};
            if ((method == "GET" || method == "HEAD") && !memory && !image.size)
            {
                resource = PublicFile(publicRoot_, path);
                if (resource && !GetFileSizeEx(resource.get(), &resourceSize))
                    resource.reset();
            }
            const HANDLE       file  = image.size ? image_ : resource.get();
            const auto         size  = memory    ? static_cast<unsigned long long>(memory->size())
                                       : image.size ? image.size
                                                    : static_cast<unsigned long long>(resourceSize.QuadPart);
            unsigned long long first = 0;
            unsigned long long last  = size ? size - 1 : 0;
            if (method != "GET" && method != "HEAD")
            {
                Send(client,
                     "HTTP/1.1 405 Method Not Allowed\r\nAllow: GET, HEAD\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
            }
            else if (!memory && !file)
            {
                Send(client,
                     "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            }
            else if (hasRange && !Range(range, size, first, last))
            {
                Send(client,
                     "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */"
                         + std::to_string(size)
                         + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            }
            else
            {
                auto        remaining = size ? last - first + 1 : 0;
                std::string reply =
                    hasRange ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
                reply += "Accept-Ranges: bytes\r\nConnection: close\r\nContent-Length: "
                         + std::to_string(remaining);
                reply += memory && (memory == &script || memory == &winpeStartup_) ? "\r\nContent-Type: text/plain\r\n"
                              : "\r\nContent-Type: application/octet-stream\r\n";
                if (hasRange)
                {
                    reply += "Content-Range: bytes " + std::to_string(first) + "-"
                             + std::to_string(last) + "/" + std::to_string(size) + "\r\n";
                }
                reply += "\r\n";
                if (!hasRange || first == 0)
                {
                    Log(L"HTTP " + std::wstring(method.begin(), method.end()) + L" "
                        + std::wstring(path.begin(), path.end()));
                }
                if (Send(client, reply) && method == "GET")
                {
                    if (memory)
                    {
                        Send(client,
                             std::string_view(*memory).substr(static_cast<size_t>(first),
                                                               static_cast<size_t>(remaining)));
                    }
                    else
                    {
                        LARGE_INTEGER position;
                        position.QuadPart = image.offset + first;
                        if (SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
                        {
                            std::array<char, 65536> buffer{};
                            while (remaining && !stopping_)
                            {
                                const auto wanted = static_cast<DWORD>(
                                    std::min<unsigned long long>(remaining, buffer.size()));
                                DWORD read = 0;
                                if (!ReadFile(file, buffer.data(), wanted, &read, nullptr) || !read
                                    || !Send(client, { buffer.data(), read }))
                                {
                                    break;
                                }
                                remaining -= read;
                            }
                        }
                    }
                }
            }
        }
        shutdown(client, SD_SEND);
        closesocket(client);
    }
}
