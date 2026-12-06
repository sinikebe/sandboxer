// Contexte OpenGL hors écran des moteurs (voir gpu.hpp).
//   Linux, Android : EGL + OpenGL ES 3.0, bibliothèques chargées par dlopen ;
//   Windows        : WGL + OpenGL 3.3, fenêtre cachée ;
//   Web            : WebGL 2 sur un canevas caché.
#include "gpu.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include <cstdlib>
#include <cstring>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if !defined(__EMSCRIPTEN__)
SbxGl sbx_gl{};
#endif

#if defined(_WIN32)
// Portables à deux cartes graphiques : demander la carte performante.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

namespace sbx::gpu {
namespace {

bool essaye = false, pret = false, flottants_ = false, es = true;
char texte[256] = "GPU NON DEMANDE";
int profondeur = 0;
GLuint vao = 0;

void raison(const char* r) { std::snprintf(texte, sizeof texte, "%s", r); }

// ---------------------------------------------------------------- plateformes
#if defined(__EMSCRIPTEN__)

EMSCRIPTEN_WEBGL_CONTEXT_HANDLE contexte = 0, precedent = 0;

bool creerContexte() {
    // Hors d'un navigateur (node, pour les essais), il n'y a pas de document.
    const int page = EM_ASM_INT({
        if (typeof document === 'undefined') return 0;
        if (!document.getElementById('sbx-gpu')) {
            var c = document.createElement('canvas');
            c.id = 'sbx-gpu'; c.width = 1; c.height = 1; c.style.display = 'none';
            document.body.appendChild(c);
        }
        return 1;
    });
    if (!page) { raison("GPU INDISPONIBLE : PAS DE NAVIGATEUR"); return false; }
    EmscriptenWebGLContextAttributes a;
    emscripten_webgl_init_context_attributes(&a);
    a.majorVersion = 2; a.minorVersion = 0;
    a.alpha = 0; a.depth = 0; a.stencil = 0; a.antialias = 0;
    a.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
    contexte = emscripten_webgl_create_context("#sbx-gpu", &a);
    if (contexte <= 0) { contexte = 0; raison("GPU INDISPONIBLE : PAS DE WEBGL 2"); return false; }
    const auto avant = emscripten_webgl_get_current_context();
    emscripten_webgl_make_context_current(contexte);
    flottants_ = emscripten_webgl_enable_extension(contexte, "EXT_color_buffer_float");
    emscripten_webgl_make_context_current(avant);
    return true;
}
void entrer() {
    precedent = emscripten_webgl_get_current_context();
    if (precedent != contexte) emscripten_webgl_make_context_current(contexte);
}
void sortir() {
    if (precedent && precedent != contexte) emscripten_webgl_make_context_current(precedent);
}

#elif defined(_WIN32)

HDC dc = nullptr, dcAvant = nullptr;
HGLRC rc = nullptr, rcAvant = nullptr;
HMODULE opengl32 = nullptr;

void* fonction(const char* nom) {
    void* p = reinterpret_cast<void*>(wglGetProcAddress(nom));
    // wglGetProcAddress rend parfois 1, 2, 3 ou -1 pour une fonction absente.
    const auto v = reinterpret_cast<std::intptr_t>(p);
    if (v >= -1 && v <= 3) p = reinterpret_cast<void*>(GetProcAddress(opengl32, nom));
    return p;
}

bool creerContexte() {
    opengl32 = LoadLibraryA("opengl32.dll");
    if (!opengl32) { raison("GPU INDISPONIBLE : PAS D'OPENGL"); return false; }
    WNDCLASSA classe{};
    classe.lpfnWndProc = DefWindowProcA;
    classe.hInstance = GetModuleHandleA(nullptr);
    classe.lpszClassName = "SandboxerGpu";
    classe.style = CS_OWNDC;
    RegisterClassA(&classe);
    HWND fenetre = CreateWindowA("SandboxerGpu", "", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, nullptr, nullptr,
                                 classe.hInstance, nullptr);
    if (!fenetre) { raison("GPU INDISPONIBLE : FENETRE CACHEE REFUSEE"); return false; }
    dc = GetDC(fenetre);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    const int format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) { raison("GPU INDISPONIBLE : FORMAT DE PIXEL REFUSE"); return false; }
    HGLRC ancien = wglCreateContext(dc);
    if (!ancien) { raison("GPU INDISPONIBLE : CONTEXTE OPENGL REFUSE"); return false; }
    dcAvant = wglGetCurrentDC();
    rcAvant = wglGetCurrentContext();
    wglMakeCurrent(dc, ancien);
    typedef HGLRC(WINAPI * Creer)(HDC, HGLRC, const int*);
    const auto creer = reinterpret_cast<Creer>(reinterpret_cast<void*>(wglGetProcAddress("wglCreateContextAttribsARB")));
    if (creer) {
        // 0x2091/0x2092 : version ; 0x9126 : profil ; 1 : profil « core ».
        const int attributs[] = {0x2091, 3, 0x2092, 3, 0x9126, 1, 0};
        rc = creer(dc, nullptr, attributs);
    }
    wglMakeCurrent(dcAvant, rcAvant);
    wglDeleteContext(ancien);
    if (!rc) { raison("GPU INDISPONIBLE : OPENGL 3.3 ABSENT (PILOTE GRAPHIQUE)"); return false; }
    es = false;
    flottants_ = true;
    return true;
}
void entrer() {
    dcAvant = wglGetCurrentDC();
    rcAvant = wglGetCurrentContext();
    if (rcAvant != rc) wglMakeCurrent(dc, rc);
}
void sortir() {
    if (rcAvant && rcAvant != rc) wglMakeCurrent(dcAvant, rcAvant);
}

#else  // Linux et Android : EGL

typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef void* EGLSurface;
typedef int EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
enum : EGLint {
    EGL_NONE_ = 0x3038, EGL_SURFACE_TYPE_ = 0x3033, EGL_PBUFFER_BIT_ = 1, EGL_RENDERABLE_TYPE_ = 0x3040,
    EGL_OPENGL_ES3_BIT_ = 0x40, EGL_CONTEXT_CLIENT_VERSION_ = 0x3098, EGL_WIDTH_ = 0x3057, EGL_HEIGHT_ = 0x3056,
    EGL_DRAW_ = 0x3059, EGL_READ_ = 0x305A, EGL_OPENGL_ES_API_ = 0x30A0, EGL_PLATFORM_SURFACELESS_MESA_ = 0x31DD,
    EGL_RED_SIZE_ = 0x3024, EGL_GREEN_SIZE_ = 0x3023, EGL_BLUE_SIZE_ = 0x3022,
};
struct Egl {
    EGLDisplay (*GetDisplay)(void*);
    EGLBoolean (*Initialize)(EGLDisplay, EGLint*, EGLint*);
    EGLBoolean (*BindAPI)(EGLenum);
    EGLenum (*QueryAPI)();
    EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
    EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
    EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*);
    EGLBoolean (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    EGLContext (*GetCurrentContext)();
    EGLDisplay (*GetCurrentDisplay)();
    EGLSurface (*GetCurrentSurface)(EGLint);
    void* (*GetProcAddress)(const char*);
} egl{};
void *libEgl = nullptr, *libGles = nullptr;
EGLDisplay affichage = nullptr, affichageAvant = nullptr;
EGLContext contexte = nullptr, contexteAvant = nullptr;
EGLSurface surface = nullptr, dessinAvant = nullptr, lectureAvant = nullptr;
EGLenum apiAvant = 0;

void* ouvrir(const char* a, const char* b) {
    void* l = dlopen(a, RTLD_NOW | RTLD_LOCAL);
    return l ? l : dlopen(b, RTLD_NOW | RTLD_LOCAL);
}
void* fonction(const char* nom) {
    void* p = dlsym(libGles, nom);
    return p ? p : egl.GetProcAddress(nom);
}

bool essayerAffichage(EGLDisplay d) {
    EGLint majeur = 0, mineur = 0;
    if (!d || !egl.Initialize(d, &majeur, &mineur)) return false;
    const EGLint config[] = {EGL_RENDERABLE_TYPE_, EGL_OPENGL_ES3_BIT_, EGL_SURFACE_TYPE_, EGL_PBUFFER_BIT_,
                             EGL_RED_SIZE_, 8, EGL_GREEN_SIZE_, 8, EGL_BLUE_SIZE_, 8, EGL_NONE_};
    EGLConfig c = nullptr;
    EGLint n = 0;
    if (!egl.ChooseConfig(d, config, &c, 1, &n) || n < 1) return false;
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION_, 3, EGL_NONE_};
    const EGLint taille[] = {EGL_WIDTH_, 1, EGL_HEIGHT_, 1, EGL_NONE_};
    EGLContext x = egl.CreateContext(d, c, nullptr, version);
    if (!x) return false;
    EGLSurface s = egl.CreatePbufferSurface(d, c, taille);
    if (!s) return false;
    affichage = d; contexte = x; surface = s;
    return true;
}

bool creerContexte() {
    libEgl = ouvrir("libEGL.so.1", "libEGL.so");
    libGles = ouvrir("libGLESv2.so.2", "libGLESv3.so");
    if (!libGles) libGles = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    if (!libEgl || !libGles) { raison("GPU INDISPONIBLE : BIBLIOTHEQUES EGL / OPENGL ES ABSENTES"); return false; }
    bool complet = true;
#define E(n) complet &= (egl.n = reinterpret_cast<decltype(egl.n)>(dlsym(libEgl, "egl" #n))) != nullptr;
    E(GetDisplay) E(Initialize) E(BindAPI) E(QueryAPI) E(ChooseConfig) E(CreateContext) E(CreatePbufferSurface)
    E(MakeCurrent) E(GetCurrentContext) E(GetCurrentDisplay) E(GetCurrentSurface) E(GetProcAddress)
#undef E
    if (!complet) { raison("GPU INDISPONIBLE : EGL INCOMPLET"); return false; }
    apiAvant = egl.QueryAPI();
    egl.BindAPI(EGL_OPENGL_ES_API_);
    // L'affichage de la coquille s'il existe, sinon celui par défaut, sinon
    // un affichage sans écran (machine sans serveur graphique, tests).
    bool ok = essayerAffichage(egl.GetCurrentDisplay()) || essayerAffichage(egl.GetDisplay(nullptr));
    if (!ok) {
        typedef EGLDisplay (*Plateforme)(EGLenum, void*, const EGLint*);
        const auto plateforme = reinterpret_cast<Plateforme>(egl.GetProcAddress("eglGetPlatformDisplayEXT"));
        ok = plateforme && essayerAffichage(plateforme(EGL_PLATFORM_SURFACELESS_MESA_, nullptr, nullptr));
    }
    if (apiAvant) egl.BindAPI(apiAvant);
    if (!ok) { raison("GPU INDISPONIBLE : PAS DE CONTEXTE OPENGL ES 3.0"); return false; }
    return true;
}
void entrer() {
    apiAvant = egl.QueryAPI();
    contexteAvant = egl.GetCurrentContext();
    affichageAvant = egl.GetCurrentDisplay();
    dessinAvant = egl.GetCurrentSurface(EGL_DRAW_);
    lectureAvant = egl.GetCurrentSurface(EGL_READ_);
    if (contexteAvant == contexte) return;
    egl.BindAPI(EGL_OPENGL_ES_API_);
    egl.MakeCurrent(affichage, surface, surface, contexte);
}
void sortir() {
    // Sans contexte précédent (ligne de commande), celui des moteurs reste courant.
    if (!contexteAvant || contexteAvant == contexte) return;
    if (apiAvant) egl.BindAPI(apiAvant);
    egl.MakeCurrent(affichageAvant, dessinAvant, lectureAvant, contexteAvant);
}

#endif

bool chargerFonctions() {
#if defined(__EMSCRIPTEN__)
    return true;
#else
    bool complet = true;
#define X(r, n, p) complet &= (sbx_gl.n = reinterpret_cast<decltype(sbx_gl.n)>(fonction("gl" #n))) != nullptr;
    SBX_GL_FONCTIONS(X)
#undef X
    sbx_gl.InvalidateFramebuffer = reinterpret_cast<decltype(sbx_gl.InvalidateFramebuffer)>(fonction("glInvalidateFramebuffer"));
    return complet;
#endif
}

bool aExtension(const char* nom) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        if (e && !std::strcmp(e, nom)) return true;
    }
    return false;
}

void initialiser() {
    essaye = true;
    const char* env = std::getenv("SBX_GPU");
    if (env && (!std::strcmp(env, "non") || !std::strcmp(env, "0"))) { raison("GPU DESACTIVE (SBX_GPU=NON)"); return; }
    if (!creerContexte()) return;
    entrer();
    if (!chargerFonctions()) { sortir(); raison("GPU INDISPONIBLE : FONCTIONS OPENGL MANQUANTES"); return; }
    const char* rendu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    if (!rendu || !version) { sortir(); raison("GPU INDISPONIBLE : CONTEXTE OPENGL INUTILISABLE"); return; }
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    flottants_ = aExtension("GL_EXT_color_buffer_float");
#endif
    (void)aExtension;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // La police de la coquille n'a que des majuscules sans accent.
    char brut[200];
    std::snprintf(brut, sizeof brut, "%s (%s)", rendu, version);
    std::size_t k = 0;
    for (const char* c = brut; *c && k + 1 < sizeof texte; ++c) {
        const unsigned char u = static_cast<unsigned char>(*c);
        texte[k++] = u >= 'a' && u <= 'z' ? char(u - 32) : (u < 127 && u >= 32 ? char(u) : '?');
    }
    texte[k] = 0;
    pret = true;
    sortir();
}

GLuint compiler(GLenum type, const char* source, std::string* erreur) {
    const char* entete = es ? "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp isampler2D;\n"
                            : "#version 330 core\n";
    const char* morceaux[] = {entete, source};
    const GLuint s = glCreateShader(type);
    glShaderSource(s, 2, morceaux, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (ok) return s;
    char journal[2048] = "";
    glGetShaderInfoLog(s, sizeof journal - 1, nullptr, journal);
    if (erreur) *erreur = journal;
    std::fprintf(stderr, "GPU : compilation refusee : %s\n", journal);
    glDeleteShader(s);
    return 0;
}

} // namespace

bool disponible() {
    if (!essaye) initialiser();
    return pret;
}
const char* description() {
    if (!essaye) initialiser();
    return texte;
}
bool flottants() { return disponible() && flottants_; }

Session::Session() {
    if (!disponible()) return;
    if (profondeur++ == 0) entrer();
    active_ = true;
}
Session::~Session() {
    if (active_ && --profondeur == 0) sortir();
}

GLuint programme(const char* fragment, std::string* erreur) {
    static const char* const sommet =
        "void main() {\n"
        "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
        "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        "}\n";
    return programmePoints(sommet, fragment, erreur);
}

GLuint programmePoints(const char* sommet, const char* fragment, std::string* erreur) {
    const GLuint v = compiler(GL_VERTEX_SHADER, sommet, erreur);
    const GLuint f = compiler(GL_FRAGMENT_SHADER, fragment, erreur);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return 0;
    }
    const GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok) return p;
    char journal[2048] = "";
    glGetProgramInfoLog(p, sizeof journal - 1, nullptr, journal);
    if (erreur) *erreur = journal;
    std::fprintf(stderr, "GPU : edition de liens refusee : %s\n", journal);
    glDeleteProgram(p);
    return 0;
}

bool creerCible(Cible& c, int largeur, int hauteur, Format format, const void* pixels) {
    detruireCible(c);
    GLint maximum = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum);
    if (largeur > maximum || hauteur > maximum) return false;
    if (format == FLOTTANTS4 && !flottants_) return false;
    glGenTextures(1, &c.texture);
    glBindTexture(GL_TEXTURE_2D, c.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (format == OCTETS4) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, largeur, hauteur, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    else if (format == ENTIERS4) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32I, largeur, hauteur, 0, GL_RGBA_INTEGER, GL_INT, pixels);
    else if (format == ENTIERS4_COURTS) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16I, largeur, hauteur, 0, GL_RGBA_INTEGER, GL_SHORT, nullptr);
    else if (format == ENTIER1) glTexImage2D(GL_TEXTURE_2D, 0, GL_R32I, largeur, hauteur, 0, GL_RED_INTEGER, GL_INT, pixels);
    else if (format == ENTIERS2) glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32I, largeur, hauteur, 0, GL_RG_INTEGER, GL_INT, pixels);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, largeur, hauteur, 0, GL_RGBA, GL_FLOAT, pixels);
    glGenFramebuffers(1, &c.cadre);
    glBindFramebuffer(GL_FRAMEBUFFER, c.cadre);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.texture, 0);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
    c.largeur = largeur;
    c.hauteur = hauteur;
    c.format = format;
    if (!ok) detruireCible(c);
    return ok;
}

void detruireCible(Cible& c) {
    if (c.cadre) glDeleteFramebuffers(1, &c.cadre);
    if (c.texture) glDeleteTextures(1, &c.texture);
    c = Cible{};
}

void lier(GLuint prog, const char* nom, int unite, GLuint texture) {
    glActiveTexture(GLenum(GL_TEXTURE0 + unite));
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(glGetUniformLocation(prog, nom), unite);
}

namespace {
struct Poste { GLuint programme; int largeur; double secondes; int passes; };
bool profilActif = false;
std::vector<Poste> postes;
std::map<GLuint, std::string> noms;
double horloge() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// Entoure une passe : file de la carte vidée avant, attendue après.
struct Mesure {
    double debut = 0;
    Mesure() { if (profilActif) { glFinish(); debut = horloge(); } }
    void finir(const Cible& c) {
        if (!profilActif) return;
        glFinish();
        const double duree = horloge() - debut;
        GLint p = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &p);
        for (auto& poste : postes)
            if (poste.programme == GLuint(p) && poste.largeur == c.largeur) { poste.secondes += duree; ++poste.passes; return; }
        postes.push_back({GLuint(p), c.largeur, duree, 1});
    }
};
} // namespace

void nommer(GLuint prog, const char* nom) { if (prog) noms[prog] = nom; }
void profiler(bool actif) { profilActif = actif; if (actif) postes.clear(); }
std::string profil(int pas) {
    std::vector<Poste> tri = postes;
    std::sort(tri.begin(), tri.end(), [](const Poste& a, const Poste& b) { return a.secondes > b.secondes; });
    std::string t;
    char ligne[96];
    double total = 0;
    for (const auto& p : tri) total += p.secondes;
    std::snprintf(ligne, sizeof ligne, "passes GPU attendues une a une, ms par pas : total %.2f", total * 1000 / std::max(pas, 1));
    t = ligne;
    for (const auto& p : tri) {
        const auto nom = noms.find(p.programme);
        std::snprintf(ligne, sizeof ligne, " ; %s %d : %.2f (%.4g)", nom != noms.end() ? nom->second.c_str() : ("p" + std::to_string(p.programme)).c_str(),
                      p.largeur, p.secondes * 1000 / std::max(pas, 1), double(p.passes) / std::max(pas, 1));
        t += ligne;
    }
    return t;
}

void dessiner(const Cible& c) {
    Mesure mesure;
    glBindFramebuffer(GL_FRAMEBUFFER, c.cadre);
    glViewport(0, 0, c.largeur, c.hauteur);
    // Le triangle couvre toute la cible : dire au pilote que l'ancien contenu
    // ne sert plus. Les cartes de téléphone (rendu par tuiles) évitent ainsi
    // de le recharger avant chaque passe.
    static const GLenum attache = GL_COLOR_ATTACHMENT0;
#if defined(__EMSCRIPTEN__)
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attache);
#else
    if (sbx_gl.InvalidateFramebuffer) sbx_gl.InvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attache);
#endif
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    mesure.finir(c);
}

void dessinerPoints(const Cible& c, int n) {
    Mesure mesure;
    glBindFramebuffer(GL_FRAMEBUFFER, c.cadre);
    glViewport(0, 0, c.largeur, c.hauteur);
    glBindVertexArray(vao);
    glDrawArrays(GL_POINTS, 0, n);
    mesure.finir(c);
}

void relire(const Cible& c, void* pixels) {
    glBindFramebuffer(GL_FRAMEBUFFER, c.cadre);
    if (c.format == ENTIERS4 || c.format == ENTIERS4_COURTS) glReadPixels(0, 0, c.largeur, c.hauteur, GL_RGBA_INTEGER, GL_INT, pixels);
    else if (c.format == ENTIER1 || c.format == ENTIERS2) return;  // jamais relues (OpenGL ES ne garantit pas la lecture d'un seul canal)
    else if (c.format == FLOTTANTS4) glReadPixels(0, 0, c.largeur, c.hauteur, GL_RGBA, GL_FLOAT, pixels);
    else glReadPixels(0, 0, c.largeur, c.hauteur, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

void ecrire(const Cible& c, const void* pixels) {
    glBindTexture(GL_TEXTURE_2D, c.texture);
    if (c.format == ENTIERS4) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RGBA_INTEGER, GL_INT, pixels);
    else if (c.format == ENTIERS4_COURTS) {
        const std::size_t n = std::size_t(c.largeur) * c.hauteur * 4;
        const int* source = static_cast<const int*>(pixels);
        std::vector<std::int16_t> courts(n);
        for (std::size_t i = 0; i < n; ++i) courts[i] = std::int16_t(source[i]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RGBA_INTEGER, GL_SHORT, courts.data());
    }
    else if (c.format == ENTIER1) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RED_INTEGER, GL_INT, pixels);
    else if (c.format == ENTIERS2) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RG_INTEGER, GL_INT, pixels);
    else if (c.format == FLOTTANTS4) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RGBA, GL_FLOAT, pixels);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c.largeur, c.hauteur, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}


const std::string& sonde() {
    static std::string texte;
    static bool faite = false;
    if (faite || !disponible()) return texte;
    faite = true;
    Session session;
    // Une passe qui recopie sa texture, avec `lectures` lectures voisines.
    const auto programmeSonde = [](int lectures) {
        std::string f = "uniform isampler2D T;\nout ivec4 couleur;\nvoid main() {\n    ivec2 p = ivec2(gl_FragCoord.xy);\n    ivec2 t = textureSize(T, 0) - 1;\n    ivec4 s = ivec4(0);\n";
        for (int i = 0; i < lectures; ++i)
            f += "    s += texelFetch(T, clamp(p + ivec2(" + std::to_string(i % 4 - 1) + ", " + std::to_string(i / 4 - 1) + "), ivec2(0), t), 0);\n";
        f += "    couleur = s & 255;\n}\n";
        return programme(f.c_str());
    };
    const GLuint une = programmeSonde(1), seize = programmeSonde(16);
    struct Essai { const char* nom; int w, h; GLenum interne, format, type; GLuint prog; };
    const Essai essais[] = {
        {"960 RGBA32I", 960, 540, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, une},
        {"960 RGBA16I", 960, 540, GL_RGBA16I, GL_RGBA_INTEGER, GL_SHORT, une},
        {"960 RG16I", 960, 540, GL_RG16I, GL_RG_INTEGER, GL_SHORT, une},
        {"960 RGBA32I 16 lectures", 960, 540, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, seize},
        {"960 RGBA16I 16 lectures", 960, 540, GL_RGBA16I, GL_RGBA_INTEGER, GL_SHORT, seize},
        {"960 RG16I 16 lectures", 960, 540, GL_RG16I, GL_RG_INTEGER, GL_SHORT, seize},
        {"480 RGBA32I", 480, 270, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, une},
        {"480 RGBA32I 16 lectures", 480, 270, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, seize},
        {"60 RGBA32I", 60, 34, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, une},
        {"60 RGBA32I 16 lectures", 60, 34, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, seize},
        {"1920 RGBA32I", 1920, 1080, GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, une},
        {"1920 RGBA16I", 1920, 1080, GL_RGBA16I, GL_RGBA_INTEGER, GL_SHORT, une},
    };
    const int passes = 64;
    char ligne[96];
    for (const Essai& e : essais) {
        GLuint tex[2] = {}, cadre[2] = {};
        bool ok = une != 0 && seize != 0;
        glGenTextures(2, tex);
        glGenFramebuffers(2, cadre);
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, tex[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GLint(e.interne), e.w, e.h, 0, e.format, e.type, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, cadre[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
            ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }
        ok = ok && glGetError() == GL_NO_ERROR;
        double duree = 0;
        if (ok) {
            glUseProgram(e.prog);
            glUniform1i(glGetUniformLocation(e.prog, "T"), 0);
            glActiveTexture(GL_TEXTURE0);
            glBindVertexArray(vao);
            // Un premier tour hors mesure (mémoire allouée, programme prêt).
            for (int tour = 0; tour < 2; ++tour) {
                glFinish();
                const double debut = horloge();
                for (int k = 0; k < passes; ++k) {
                    glBindTexture(GL_TEXTURE_2D, tex[k & 1]);
                    glBindFramebuffer(GL_FRAMEBUFFER, cadre[1 - (k & 1)]);
                    glViewport(0, 0, e.w, e.h);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                }
                glFinish();
                duree = horloge() - debut;
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(2, cadre);
        glDeleteTextures(2, tex);
        if (ok) std::snprintf(ligne, sizeof ligne, "%s%s : %.3f", texte.empty() ? "" : " ; ", e.nom, duree * 1000 / passes);
        else std::snprintf(ligne, sizeof ligne, "%s%s : refuse", texte.empty() ? "" : " ; ", e.nom);
        texte += ligne;
    }
    if (une) glDeleteProgram(une);
    if (seize) glDeleteProgram(seize);
    glFinish();
    // Attente seule, sans rien à faire : le coût fixe de chaque fin de pas.
    double debut = horloge();
    for (int k = 0; k < 16; ++k) glFinish();
    std::snprintf(ligne, sizeof ligne, " ; attente a vide : %.3f", (horloge() - debut) * 1000 / 16);
    texte += ligne;
    return texte;
}

} // namespace sbx::gpu
