#include <windows.h>
#include <winhttp.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <memory>
#include <string>

namespace
{
    using InternetHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

    void ShowStorage()
    {
        std::puts("Disques et volumes detectes par WinPE");
        std::fflush(stdout);
        // Only query storage. The pipe keeps the commands in memory.
        if (std::system(
                "(echo list disk&echo list volume&echo exit)|X:\\Windows\\System32\\diskpart.exe"))
            std::puts("Pour consulter les disques, lancez diskpart puis list disk et list volume.");
    }

    bool Download(const wchar_t* url, const std::wstring& path, unsigned long long size)
    {
        URL_COMPONENTS parts{};
        parts.dwStructSize     = sizeof(parts);
        parts.dwHostNameLength = parts.dwUrlPathLength = DWORD(-1);
        if (!WinHttpCrackUrl(url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTP)
            return false;
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        InternetHandle     session(
            WinHttpOpen(L"GaspardPXE", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
            WinHttpCloseHandle);
        if (!session)
            return false;
        InternetHandle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0),
                                  WinHttpCloseHandle);
        if (!connection)
            return false;
        InternetHandle request(
            WinHttpOpenRequest(
                connection.get(), L"GET", parts.lpszUrlPath, nullptr, nullptr, nullptr, 0),
            WinHttpCloseHandle);
        DWORD status = 0;
        DWORD length = sizeof(status);
        if (!request || !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0)
            || !WinHttpReceiveResponse(request.get(), nullptr)
            || !WinHttpQueryHeaders(request.get(),
                                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    nullptr,
                                    &status,
                                    &length,
                                    nullptr)
            || status != 200)
            return false;

        HANDLE file = CreateFileW(
            path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        std::array<char, 65536> buffer;
        unsigned long long      received = 0;
        int                     percent  = -1;
        while (received < size)
        {
            DWORD count   = 0;
            DWORD written = 0;
            if (!WinHttpReadData(
                    request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count)
                || !count || count > size - received
                || !WriteFile(file, buffer.data(), count, &written, nullptr) || count != written)
                break;
            received += count;
            const int progress = static_cast<int>(received * 100 / size);
            if (progress != percent)
            {
                percent = progress;
                std::printf("\rTelechargement de Windows... %d %%", percent);
                std::fflush(stdout);
            }
        }
        std::puts("");
        const bool complete = received == size && FlushFileBuffers(file);
        CloseHandle(file);
        if (!complete)
            DeleteFileW(path.c_str());
        return complete;
    }
}  // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3)
        return 1;
    const auto size = _wcstoui64(argv[2], nullptr, 10);
    if (!size)
        return 1;
    std::printf("GaspardPXE - Installation Windows (%.2f Gio)\n", size / 1073741824.0);
    std::puts("Choisissez un volume NTFS a conserver pendant l'installation.");
    std::puts("Ne formatez pas ce volume dans Windows Setup.");
    std::wstring available;
    wchar_t      root[] = L"A:\\";
    while (available.empty())
    {
        for (wchar_t drive = L'A'; drive <= L'Z'; ++drive)
        {
            root[0]         = drive;
            const auto type = GetDriveTypeW(root);
            if (drive == L'X' || (type != DRIVE_FIXED && type != DRIVE_REMOVABLE))
                continue;
            wchar_t        filesystem[32]{};
            ULARGE_INTEGER freeSpace{};
            if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, filesystem, 32)
                || !GetDiskFreeSpaceExW(root, &freeSpace, nullptr, nullptr))
            {
                std::printf("  %lc:  Volume inaccessible ou verrouille.\n", drive);
                continue;
            }
            const bool  ntfs        = !_wcsicmp(filesystem, L"NTFS");
            const bool  enoughSpace = freeSpace.QuadPart >= size;
            const char* status      = !ntfs          ? "NTFS requis"
                                      : !enoughSpace ? "Espace insuffisant"
                                                     : "Disponible";
            std::printf("  %lc:  %ls  %.2f Gio libres  %s\n",
                        drive,
                        filesystem,
                        freeSpace.QuadPart / 1073741824.0,
                        status);
            if (ntfs && enoughSpace)
                available += drive;
        }
        if (available.empty())
        {
            ShowStorage();
            std::printf("Aucun volume NTFS accessible avec une lettre et %.2f Gio libres.\n",
                        size / 1073741824.0);
            std::puts("Un disque vierge a besoin d'un volume pour stocker l'image.");
            std::puts("Entree pour verifier a nouveau, Q pour revenir a la console.");
            char input[16]{};
            if (!std::fgets(input, sizeof(input), stdin) || input[0] == 'q' || input[0] == 'Q')
                return 1;
        }
    }
    std::printf("Lettre du volume : ");
    char input[16]{};
    if (!std::fgets(input, sizeof(input), stdin))
        return 1;
    root[0] = static_cast<wchar_t>(std::towupper(input[0]));
    if (available.find(root[0]) == std::wstring::npos)
        return 1;
    const std::wstring path = std::wstring(root) + L"GaspardPXE-"
                              + std::to_wstring(GetTickCount64())
                              + (std::wstring(argv[1]).ends_with(L".esd") ? L".esd" : L".wim");
    if (!Download(argv[1], path, size))
    {
        std::puts("Echec du transfert. Verifiez la connexion et l'espace disponible.");
        return 1;
    }
    std::wstring command = L"X:\\sources\\setup.exe /InstallFrom " + path;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr,
                        command.data(),
                        nullptr,
                        nullptr,
                        FALSE,
                        0,
                        nullptr,
                        L"X:\\sources",
                        &startup,
                        &process))
    {
        std::puts("Impossible de lancer Windows Setup.");
        return 1;
    }
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    CloseHandle(process.hProcess);
    return 0;
}
