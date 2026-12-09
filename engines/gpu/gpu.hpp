// Calcul sur GPU pour les moteurs : un contexte OpenGL hors écran, propre aux
// moteurs, et quelques aides (programme, texture, cadre de rendu).
//
// Technique : passes de « fragment shader » qui lisent une texture et écrivent
// dans une autre (ping-pong). C'est le plus petit dénominateur commun des
// quatre plateformes : OpenGL ES 3.0 (Android, Linux par EGL), WebGL 2 (web) et
// OpenGL 3.3 (Windows par WGL). Pas de « compute shader » : WebGL 2 n'en a pas.
//
// Le contexte est créé à la première demande, sans fenêtre, et ne touche pas à
// celui de la coquille : une Session rend le contexte des moteurs courant et
// rétablit le précédent à sa destruction. Si la création échoue (pas de pilote,
// pas de GPU), disponible() rend faux et les moteurs restent sur le CPU.
//
// La variable d'environnement SBX_GPU=non force l'indisponibilité (essais).
#pragma once
#include <string>

// Socle en bibliothèque partagée (SBX_SHARED) : fonctions et données que les
// moteurs GPU et le banc y prennent. Sans effet en bibliothèque statique.
#if defined(_WIN32) && defined(SBX_GPU_BUILDING_SHARED)
#define SBX_GPU_API __declspec(dllexport)
#elif defined(_WIN32) && defined(SBX_GPU_USING_SHARED)
#define SBX_GPU_API __declspec(dllimport)
#elif defined(__GNUC__)
#define SBX_GPU_API __attribute__((visibility("default")))
#else
#define SBX_GPU_API
#endif

#if defined(__EMSCRIPTEN__)
#include <GLES3/gl3.h>
#else
// Linux, Android et Windows : bibliothèques chargées à l'exécution (le binaire
// démarre aussi sur une machine sans OpenGL). Types, constantes et fonctions
// d'OpenGL ES 3.0 utilisés par les moteurs, déclarés ici pour ne dépendre
// d'aucun en-tête du système.
#include <cstddef>
#include <cstdint>
#if defined(_WIN32)
#define SBX_GL_APPEL __stdcall
#else
#define SBX_GL_APPEL
#endif
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned int GLbitfield;
#define GL_NO_ERROR 0
#define GL_POINTS 0x0000
#define GL_TRIANGLES 0x0004
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_INT 0x1404
#define GL_FLOAT 0x1406
#define GL_HALF_FLOAT 0x140B
#define GL_RED 0x1903
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_R8 0x8229
#define GL_RGBA16F 0x881A
#define GL_RGBA32F 0x8814
#define GL_RGBA32I 0x8D82
#define GL_RGBA16I 0x8D88
#define GL_RG16I 0x8239
#define GL_RG_INTEGER 0x8228
#define GL_RG32I 0x823B
#define GL_SHORT 0x1402
#define GL_R32I 0x8235
#define GL_RED_INTEGER 0x8D94
#define GL_RGBA_INTEGER 0x8D99
#define GL_NEAREST 0x2600
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_TEXTURE0 0x84C0
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_NUM_EXTENSIONS 0x821D
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_BLEND 0x0BE2
#define GL_DEPTH_TEST 0x0B71
#define GL_SCISSOR_TEST 0x0C11
#define GL_DITHER 0x0BD0
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_CURRENT_PROGRAM 0x8B8D

// X(retour, nom, paramètres)
#define SBX_GL_FONCTIONS(X) \
    X(GLenum, GetError, (void)) \
    X(const GLubyte*, GetString, (GLenum)) \
    X(const GLubyte*, GetStringi, (GLenum, GLuint)) \
    X(void, GetIntegerv, (GLenum, GLint*)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Disable, (GLenum)) \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, PixelStorei, (GLenum, GLint)) \
    X(void, Finish, (void)) \
    X(void, Flush, (void)) \
    X(void, GenTextures, (GLsizei, GLuint*)) \
    X(void, DeleteTextures, (GLsizei, const GLuint*)) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, ActiveTexture, (GLenum)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, GenFramebuffers, (GLsizei, GLuint*)) \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint*)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(void, DrawBuffers, (GLsizei, const GLenum*)) \
    X(void, GenVertexArrays, (GLsizei, GLuint*)) \
    X(void, BindVertexArray, (GLuint)) \
    X(GLuint, CreateShader, (GLenum)) \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(void, CompileShader, (GLuint)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint*)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(void, DeleteShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) \
    X(void, AttachShader, (GLuint, GLuint)) \
    X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint*)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(void, DeleteProgram, (GLuint)) \
    X(void, UseProgram, (GLuint)) \
    X(GLint, GetUniformLocation, (GLuint, const GLchar*)) \
    X(void, Uniform1i, (GLint, GLint)) \
    X(void, Uniform2i, (GLint, GLint, GLint)) \
    X(void, Uniform1ui, (GLint, GLuint)) \
    X(void, Uniform1f, (GLint, GLfloat)) \
    X(void, Uniform2f, (GLint, GLfloat, GLfloat)) \
    X(void, Uniform4i, (GLint, GLint, GLint, GLint, GLint)) \
    X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, Uniform1fv, (GLint, GLsizei, const GLfloat*))

struct SbxGl {
#define X(r, n, p) r (SBX_GL_APPEL *n) p;
    SBX_GL_FONCTIONS(X)
#undef X
    // Facultative (OpenGL ES 3.0 ; OpenGL 4.3 sur Windows) : nulle si absente.
    void (SBX_GL_APPEL *InvalidateFramebuffer)(GLenum, GLsizei, const GLenum*);
};
extern SBX_GPU_API SbxGl sbx_gl;
#define glGetError sbx_gl.GetError
#define glGetString sbx_gl.GetString
#define glGetStringi sbx_gl.GetStringi
#define glGetIntegerv sbx_gl.GetIntegerv
#define glViewport sbx_gl.Viewport
#define glDisable sbx_gl.Disable
#define glColorMask sbx_gl.ColorMask
#define glPixelStorei sbx_gl.PixelStorei
#define glFinish sbx_gl.Finish
#define glFlush sbx_gl.Flush
#define glGenTextures sbx_gl.GenTextures
#define glDeleteTextures sbx_gl.DeleteTextures
#define glBindTexture sbx_gl.BindTexture
#define glTexImage2D sbx_gl.TexImage2D
#define glTexSubImage2D sbx_gl.TexSubImage2D
#define glTexParameteri sbx_gl.TexParameteri
#define glActiveTexture sbx_gl.ActiveTexture
#define glReadPixels sbx_gl.ReadPixels
#define glDrawArrays sbx_gl.DrawArrays
#define glGenFramebuffers sbx_gl.GenFramebuffers
#define glDeleteFramebuffers sbx_gl.DeleteFramebuffers
#define glBindFramebuffer sbx_gl.BindFramebuffer
#define glFramebufferTexture2D sbx_gl.FramebufferTexture2D
#define glCheckFramebufferStatus sbx_gl.CheckFramebufferStatus
#define glDrawBuffers sbx_gl.DrawBuffers
#define glGenVertexArrays sbx_gl.GenVertexArrays
#define glBindVertexArray sbx_gl.BindVertexArray
#define glCreateShader sbx_gl.CreateShader
#define glShaderSource sbx_gl.ShaderSource
#define glCompileShader sbx_gl.CompileShader
#define glGetShaderiv sbx_gl.GetShaderiv
#define glGetShaderInfoLog sbx_gl.GetShaderInfoLog
#define glDeleteShader sbx_gl.DeleteShader
#define glCreateProgram sbx_gl.CreateProgram
#define glAttachShader sbx_gl.AttachShader
#define glLinkProgram sbx_gl.LinkProgram
#define glGetProgramiv sbx_gl.GetProgramiv
#define glGetProgramInfoLog sbx_gl.GetProgramInfoLog
#define glDeleteProgram sbx_gl.DeleteProgram
#define glUseProgram sbx_gl.UseProgram
#define glGetUniformLocation sbx_gl.GetUniformLocation
#define glUniform1i sbx_gl.Uniform1i
#define glUniform2i sbx_gl.Uniform2i
#define glUniform1ui sbx_gl.Uniform1ui
#define glUniform1f sbx_gl.Uniform1f
#define glUniform2f sbx_gl.Uniform2f
#define glUniform4i sbx_gl.Uniform4i
#define glUniform4f sbx_gl.Uniform4f
#define glUniform1fv sbx_gl.Uniform1fv
#endif

namespace sbx::gpu {

// Vrai si le contexte des moteurs existe (créé à la première demande).
SBX_GPU_API bool disponible();
// Nom du GPU et version d'OpenGL, ou raison de l'indisponibilité (ASCII).
SBX_GPU_API const char* description();
// Vrai si le GPU sait écrire dans des textures de nombres flottants (LBM).
SBX_GPU_API bool flottants();

// Rend le contexte des moteurs courant ; rétablit le précédent à la fin.
// Imbrication permise. Sans effet si le GPU est indisponible.
class SBX_GPU_API Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
private:
    bool active_ = false;
};

// Les fonctions suivantes demandent une Session ouverte.

// Compile un programme à partir du corps d'un fragment shader (GLSL ES 3.0,
// sans ligne #version ni precision : elles sont ajoutées selon la plateforme).
// La sortie se déclare « out vec4 couleur; ». Renvoie 0 en cas d'échec.
SBX_GPU_API GLuint programme(const char* fragment, std::string* erreur = nullptr);
// Même chose avec un « vertex shader » fourni (corps GLSL ES 3.0), pour les
// passes qui dessinent des points (dessinerPoints).
SBX_GPU_API GLuint programmePoints(const char* sommet, const char* fragment, std::string* erreur = nullptr);

// Texture sans filtrage (lue par texelFetch) et son cadre de rendu.
struct Cible {
    GLuint texture = 0, cadre = 0;
    int largeur = 0, hauteur = 0;
    int format = 0;
};
// ENTIERS4 : quatre entiers signés de 32 bits (isampler2D, sortie « out ivec4 »),
// toujours disponible ; le calcul entier donne le même résultat que le CPU.
// ENTIER1 : un seul entier signé de 32 bits par pixel (grilles de recherche).
// ENTIERS2 : deux entiers signés de 32 bits par pixel (grille de recherche à deux places).
// ENTIERS4_COURTS : quatre entiers signés de 16 bits, lus et relus comme
// ENTIERS4 (isampler2D, tableaux d'entiers de 32 bits côté CPU) : deux fois
// moins de mémoire à écrire par passe, pour des valeurs entre -32768 et 32767.
enum Format { OCTETS4, FLOTTANTS4, ENTIERS4, ENTIER1, ENTIERS4_COURTS, ENTIERS2 };
SBX_GPU_API bool creerCible(Cible& c, int largeur, int hauteur, Format format, const void* pixels = nullptr);
SBX_GPU_API void detruireCible(Cible& c);
// Lie `texture` à l'unité `unite` et au sampler `nom` du programme courant.
SBX_GPU_API void lier(GLuint prog, const char* nom, int unite, GLuint texture);
// Dessine un triangle plein cadre dans `c` avec le programme courant.
SBX_GPU_API void dessiner(const Cible& c);
// Dessine `n` points dans `c` avec le programme courant (programmePoints) : le
// « vertex shader » place chaque point d'après gl_VertexID.
SBX_GPU_API void dessinerPoints(const Cible& c, int n);
// Relit `c` en entier (4 octets, 4 flottants ou 4 entiers par pixel selon son format).
SBX_GPU_API void relire(const Cible& c, void* pixels);
// Remplace le contenu de `c`.
SBX_GPU_API void ecrire(const Cible& c, const void* pixels);

// Mesure du temps de chaque passe (banc) : tant que le profil est actif,
// dessiner() et dessinerPoints() attendent la carte avant et après la passe
// et rangent la durée sous le nom du programme et la largeur de la cible. Les
// pas sont alors bien plus lents : à n'activer que pour quelques pas.
// nommer() donne un nom lisible à un programme (sinon « p<numéro> »).
SBX_GPU_API void nommer(GLuint prog, const char* nom);
SBX_GPU_API void profiler(bool actif);
// « nom largeur : ms par pas (passes par pas) ; ... », du plus long au plus court.
SBX_GPU_API std::string profil(int pas);
// Sonde (banc) : coût réel d'une passe sur cette carte, mesuré sur 64 passes
// enchaînées et attendues une seule fois, selon la taille de la cible, son
// format et le nombre de lectures de texture. Calculée une fois ; vide sans GPU.
SBX_GPU_API const std::string& sonde();

} // namespace sbx::gpu
