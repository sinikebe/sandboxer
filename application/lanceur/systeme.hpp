// Fonctions système du lanceur et de la coquille : chemin de l'exécutable,
// remplacement atomique d'un fichier, lancement et attente d'un processus,
// téléchargement HTTPS (WinHTTP sous Windows, curl ailleurs).
#pragma once
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace sbx::sys {

namespace fs = std::filesystem;

inline fs::path executable() {
#ifdef _WIN32
    wchar_t tampon[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, tampon, DWORD(std::size(tampon)));
    return fs::path(std::wstring(tampon, n));
#else
    std::error_code e;
    auto p = fs::read_symlink("/proc/self/exe", e);
    return e ? fs::path("sandboxer") : p;
#endif
}

inline bool lireFichier(const fs::path& p, std::vector<unsigned char>& d) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    d.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

inline std::string lireTexte(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return f ? std::string(std::istreambuf_iterator<char>(f), {}) : std::string();
}

// Écrit dans un fichier temporaire puis remplace la cible en une opération :
// une interruption laisse l'ancien contenu ou le nouveau, jamais un fichier vide.
inline bool ecrireAtomique(const fs::path& p, const std::string& contenu) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << contenu;
        f.flush();
        if (!f) return false;
    }
#ifdef _WIN32
    return MoveFileExW(tmp.wstring().c_str(), p.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code e;
    fs::rename(tmp, p, e);
    return !e;
#endif
}

inline bool remplacer(const fs::path& source, const fs::path& cible) {
#ifdef _WIN32
    return MoveFileExW(source.wstring().c_str(), cible.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code e;
    fs::rename(source, cible, e);
    return !e;
#endif
}

struct Processus {
#ifdef _WIN32
    HANDLE h = nullptr;
#else
    pid_t pid = -1;
#endif
    bool valide() const {
#ifdef _WIN32
        return h != nullptr;
#else
        return pid > 0;
#endif
    }
    // Renvoie vrai si le processus s'est terminé ; `code` reçoit son code de sortie.
    bool termine(int& code) {
#ifdef _WIN32
        if (!h) return true;
        if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) return false;
        DWORD c = 0;
        GetExitCodeProcess(h, &c);
        code = int(c);
        CloseHandle(h);
        h = nullptr;
        return true;
#else
        if (pid <= 0) return true;
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == 0) return false;
        code = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
        pid = -1;
        return true;
#endif
    }
    void liberer() {
#ifdef _WIN32
        if (h) CloseHandle(h);
        h = nullptr;
#else
        pid = -1;
#endif
    }
};

inline Processus lancer(const fs::path& programme, const std::vector<std::string>& args) {
    Processus p;
#ifdef _WIN32
    std::wstring ligne = L"\"" + programme.wstring() + L"\"";
    for (const auto& a : args) ligne += L" \"" + fs::u8path(a).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> tampon(ligne.begin(), ligne.end());
    tampon.push_back(0);
    if (CreateProcessW(programme.wstring().c_str(), tampon.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       programme.parent_path().wstring().c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        p.h = pi.hProcess;
    }
#else
    pid_t pid = fork();
    if (pid == 0) {
        std::vector<std::string> tous{programme.string()};
        tous.insert(tous.end(), args.begin(), args.end());
        std::vector<char*> argv;
        for (auto& a : tous) argv.push_back(a.data());
        argv.push_back(nullptr);
        execv(programme.c_str(), argv.data());
        _exit(127);
    }
    p.pid = pid;
#endif
    return p;
}

inline void rendreExecutable(const fs::path& p) {
#ifndef _WIN32
    std::error_code e;
    fs::permissions(p, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                           fs::perms::others_read | fs::perms::others_exec, e);
#else
    (void)p;
#endif
}

// Télécharge une URL HTTPS. `accept` : en-tête Accept (vide pour la valeur par défaut).
inline bool telecharger(const std::string& url, std::vector<unsigned char>& donnees, std::string& erreur,
                        const std::string& accept = "") {
    donnees.clear();
#ifdef _WIN32
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t hote[256], chemin[4096];
    uc.lpszHostName = hote; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = chemin; uc.dwUrlPathLength = 4096;
    const std::wstring wurl(url.begin(), url.end());
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { erreur = "ADRESSE INVALIDE"; return false; }
    HINTERNET s = WinHttpOpen(L"sandboxer-lanceur", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"sandboxer-lanceur", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { erreur = "WINHTTP INDISPONIBLE"; return false; }
    HINTERNET c = WinHttpConnect(s, hote, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", chemin, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (r) {
        std::wstring entetes = L"User-Agent: sandboxer-lanceur\r\n";
        if (!accept.empty()) entetes += L"Accept: " + std::wstring(accept.begin(), accept.end()) + L"\r\n";
        if (WinHttpSendRequest(r, entetes.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, nullptr)) {
            DWORD statut = 0, taille = sizeof statut;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &statut, &taille, nullptr);
            DWORD dispo = 0;
            while (WinHttpQueryDataAvailable(r, &dispo) && dispo) {
                std::size_t debut = donnees.size();
                donnees.resize(debut + dispo);
                DWORD lu = 0;
                if (!WinHttpReadData(r, donnees.data() + debut, dispo, &lu)) break;
                donnees.resize(debut + lu);
            }
            ok = statut == 200;
            if (!ok) erreur = "HTTP " + std::to_string(statut);
        } else erreur = "CONNEXION IMPOSSIBLE";
        WinHttpCloseHandle(r);
    } else erreur = "CONNEXION IMPOSSIBLE";
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
#else
    const auto tmp = fs::temp_directory_path() / ("sandboxer-" + std::to_string(getpid()) + "-" +
                                                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string cmd = "curl -fsSL -A sandboxer-lanceur";
    if (!accept.empty()) cmd += " -H 'Accept: " + accept + "'";
    cmd += " -o '" + tmp.string() + "' '" + url + "'";
    const int r = std::system(cmd.c_str());
    const bool ok = r == 0 && lireFichier(tmp, donnees);
    std::error_code e;
    fs::remove(tmp, e);
    if (!ok) erreur = "TELECHARGEMENT IMPOSSIBLE (CURL)";
    return ok;
#endif
}

} // namespace sbx::sys
