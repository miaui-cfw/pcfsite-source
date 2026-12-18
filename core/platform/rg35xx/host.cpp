// PCF7 — el anfitrión de la consola RG35XX (Cortex-A9, MinUI): SDL2 + GLES2 en lugar de main.cpp (SDL3).
//
// Solo para los juegos de MS-DOS (PC Fútbol 4.0). El hilo principal lleva la ventana GLES2 de 640x480, los botones y
// la presentación; el juego corre en su hilo (dos.cpp pone además el del temporizador, que compone la VGA). La
// pantalla del juego va píxel a píxel: los menús (modo 12h, 640x480) llenan el panel y el partido (modo X, 320x200)
// va al doble, 640x400 entre bandas negras.
//
// Todo vive en la carpeta del programa (el .pak de MinUI): la instalación en FUTBOL4/ (no se modifica) y lo que el
// juego escribe en saves/ (la capa de escritura de vfs.cpp). No se escribe ningún registro en la tarjeta.
//
// Variables de entorno (pruebas; ninguna hace falta):
//   PCF7_WORK, PCF7_GAME, PCF7_ESCRITURA   carpetas (por defecto, junto al programa: ., FUTBOL4, saves)
//   PCF7_SCRIPT[_<PROGRAMA>]              guion de entrada "ms:op:a:b;…" (click/move/down/up x y, key vk scan, keydown/keyup,
//                                         pad n: el botón n del mando, shot n: captura)
//   PCF7_SHOT, PCF7_SHOT_MS               capturas: la imagen presentada en RGB565 crudo (640x480) cada tantos ms
//   PCF7_TIMEOUT                          segundos hasta cerrar (como SIGTERM)
//   PCF7_STATS=1                          cada 10 s: fotogramas, IRQ del temporizador, pila, tiempos
//   PCF7_PILA_KB                          pila de C del hilo del juego (por defecto PILA_KB)
//   PCF7_NOMBRE (o --name=)               el nombre que llevan los textos que el juego pide vacíos (MIAU)
#include "display.h"
#include "menus.h"
#include "plat.h"

#include <GLES2/gl2.h>
#include <SDL.h>

#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <execinfo.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <atomic>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

int run_game(const char *membin);   // loader.cpp
std::string dos_siguiente();        // dos.cpp
u32 ticks_ms();                     // kernel32.cpp
void dos_joystick(u32 estado);      // dos.cpp
extern std::string g_imagen_error;  // imagen.cpp
extern bool g_salida_programa;      // loader.cpp

namespace {

constexpr int PILA_KB = 256;    // medido con PCF7_STATS (pila pintada): 14 KB como mucho (menús y partido)

std::atomic<bool> g_game_done{false}, g_quit{false};
int g_rc = 0;
std::string g_exe_dir;
u8 *g_pila = nullptr;
size_t g_pila_n = 0;

const char *env(const char *k) { const char *v = std::getenv(k); return v && *v ? v : nullptr; }

// lo único que se escribe siempre (stderr): por qué el programa no puede seguir
void fallo(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void fallo(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}

double now_ms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

void *game_thread(void *) {
    g_rc = run_game("");   // sin mem.bin: la imagen se construye con los ficheros del juego (imagen.cpp)
    g_game_done = true;
    return nullptr;
}

void on_signal(int) { g_quit = true; }

// un fallo: dónde (pc, lr y la dirección), para addr2line con el ejecutable sin recortar
void on_fault(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = (ucontext_t *)ctx;
    char b[160];
    int n = snprintf(b, sizeof b, "FALLO señal %d en %p: pc %08lx lr %08lx sp %08lx\n", sig, si->si_addr, (unsigned long)uc->uc_mcontext.arm_pc,
                     (unsigned long)uc->uc_mcontext.arm_lr, (unsigned long)uc->uc_mcontext.arm_sp);
    if (write(2, b, (size_t)n) < 0) {}
    if (FILE *m = std::fopen("/proc/self/maps", "r")) {   // la biblioteca del pc y la del lr
        char l[256];
        unsigned long pc = uc->uc_mcontext.arm_pc, lr = uc->uc_mcontext.arm_lr;
        while (std::fgets(l, sizeof l, m)) {
            unsigned long lo, hi;
            if (std::sscanf(l, "%lx-%lx", &lo, &hi) == 2 && ((pc >= lo && pc < hi) || (lr >= lo && lr < hi))) std::fputs(l, stderr);
        }
        std::fclose(m);
    }
    {   // palabras de la pila que caen en código (r-xp): quién llamó (raise no se desenrolla)
        unsigned long *sp = (unsigned long *)uc->uc_mcontext.arm_sp;
        std::vector<std::pair<unsigned long, unsigned long>> code;
        std::vector<std::string> names;
        if (FILE *m = std::fopen("/proc/self/maps", "r")) {
            char l[256];
            while (std::fgets(l, sizeof l, m)) {
                unsigned long lo, hi; char perm[8] = {};
                if (std::sscanf(l, "%lx-%lx %7s", &lo, &hi, perm) == 3 && perm[2] == 'x') {
                    code.push_back({lo, hi});
                    const char *nm = std::strrchr(l, '/');
                    names.push_back(nm ? std::string(nm + 1, std::strcspn(nm + 1, "\n")) : "?");
                }
            }
            std::fclose(m);
        }
        for (int i = 0; i < 512; i++)
            for (size_t k = 0; k < code.size(); k++)
                if (sp[i] >= code[k].first && sp[i] < code[k].second)
                    std::fprintf(stderr, "  pila[%d] %08lx %s+%lx\n", i, sp[i], names[k].c_str(), sp[i] - code[k].first);
    }
    void *bt[32];
    int nb = backtrace(bt, 32);
    backtrace_symbols_fd(bt, nb, 2);
    signal(sig, SIG_DFL);
    raise(sig);
}

// ---------------------------------------------------------------- pantalla (GLES2)

SDL_Window *g_win = nullptr;
SDL_GLContext g_ctx = nullptr;
GLuint g_prog = 0, g_tex[3];
int g_tex_i = 0;
u16 g_pix[640 * 480];
u16 g_pal565[256];

GLuint shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[512]; glGetShaderInfoLog(s, sizeof log, nullptr, log); fallo("shader: %s", log); }
    return s;
}

void negro() {   // los tres búferes del panel
    for (int i = 0; i < 3; i++) { glClear(GL_COLOR_BUFFER_BIT); SDL_GL_SwapWindow(g_win); }
}

bool gl_init() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    g_win = SDL_CreateWindow(JUEGO_NOMBRE, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 640, 480, SDL_WINDOW_OPENGL);
    if (!g_win || !(g_ctx = SDL_GL_CreateContext(g_win))) { fallo("ventana GL: %s", SDL_GetError()); return false; }
    SDL_GL_SetSwapInterval(1);
    SDL_ShowCursor(SDL_DISABLE);
    static const char *vs = "attribute vec2 pos; attribute vec2 uv; varying vec2 v;\n"
                            "void main() { v = uv; gl_Position = vec4(pos, 0.0, 1.0); }\n";
    static const char *fs = "precision mediump float; varying vec2 v; uniform sampler2D t;\n"
                            "void main() { gl_FragColor = texture2D(t, v); }\n";
    g_prog = glCreateProgram();
    glAttachShader(g_prog, shader(GL_VERTEX_SHADER, vs));
    glAttachShader(g_prog, shader(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(g_prog, 0, "pos");
    glBindAttribLocation(g_prog, 1, "uv");
    glLinkProgram(g_prog);
    glUseProgram(g_prog);
    glUniform1i(glGetUniformLocation(g_prog, "t"), 0);
    glGenTextures(3, g_tex);
    for (int i = 0; i < 3; i++) {   // tres texturas por turno: el SGX copia la que aún lee un fotograma en vuelo
        glBindTexture(GL_TEXTURE_2D, g_tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 640, 480, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, nullptr);
    }
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glViewport(0, 0, 640, 480);
    glClearColor(0, 0, 0, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    negro();
    return true;
}

#ifdef RG35XX_TRAZA   // (las compilaciones de prueba: PCF7_STATS)
struct Stats {
    double desde = 0, conv_sum = 0, conv_max = 0, swap_sum = 0, resp_sum = 0, resp_max = 0;
    u32 presentados = 0, frames_juego = 0, ult_frame = 0, filas_sum = 0, resp_n = 0;
} g_st;
#define MIDE(...) __VA_ARGS__
#else
#define MIDE(...)
#endif

// La pantalla del juego (8 bits + paleta, display.h) → RGB565 → textura → panel. Devuelve false si no ha cambiado.
// Solo se convierten y suben las filas que han cambiado: una sombra de 8 bits de la última imagen (y su paleta) dice
// cuáles; cada una de las tres texturas se puso al día hace tres imágenes, así que recibe la unión de las tres últimas.
int g_scr_w = 640, g_scr_h = 480;
u8 g_sombra[640 * 480];
u32 g_sombra_pal[256];
struct Filas { int y0 = 0, y1 = -1; } g_filas[3];   // las filas cambiadas de las tres últimas imágenes
int g_filas_i = 0;
MIDE(double g_t_entrada = 0;)   // la última pulsación (para medir cuánto tarda en verse)

u32 g_ult_frame = ~0u;   // la última imagen del juego presentada
bool presentar(bool forzar) {
    u32 &ult = g_ult_frame;
    Display &d = display();
    MIDE(double t0 = now_ms();)
    int w, h, y0 = 0, y1 = -1;
    {
        std::lock_guard<std::mutex> lk(d.mx);
        const Screen &s = d.screen;
        if (!forzar && s.frame == ult) return false;
        ult = s.frame;
        if (!s.fb || s.bpp != 8) return false;
        w = std::min(s.w, 640); h = std::min(s.h, 480);
        bool todo = forzar || w != g_scr_w || h != g_scr_h || std::memcmp(g_sombra_pal, s.pal, sizeof g_sombra_pal) != 0;
        if (todo) {
            std::memcpy(g_sombra_pal, s.pal, sizeof g_sombra_pal);
            for (int i = 0; i < 256; i++) {
                u32 c = s.pal[i];
                g_pal565[i] = (u16)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
            }
        }
        for (int y = 0; y < h; y++) {
            const u8 *src = MEM + s.fb + (size_t)y * s.pitch;
            u8 *sh = g_sombra + (size_t)y * w;
            if (!todo && std::memcmp(sh, src, (size_t)w) == 0) continue;
            std::memcpy(sh, src, (size_t)w);
            u16 *dst = g_pix + (size_t)y * w;
            for (int x = 0; x < w; x++) dst[x] = g_pal565[src[x]];
            if (y1 < 0) y0 = y;
            y1 = y;
        }
        if (todo) for (Filas &f : g_filas) f = {0, h - 1};   // tamaño o paleta nuevos: las tres texturas enteras
    }
    g_filas[g_filas_i] = {y0, y1};
    g_filas_i = (g_filas_i + 1) % 3;
    int u0 = h, u1 = -1;
    for (const Filas &f : g_filas) if (f.y1 >= f.y0) { u0 = std::min(u0, f.y0); u1 = std::max(u1, f.y1); }
    if (y1 < 0 && u1 < 0) return false;   // la imagen no ha cambiado (ni queda textura por poner al día)
    MIDE(g_st.frames_juego++;)
    g_scr_w = w; g_scr_h = h;
    glBindTexture(GL_TEXTURE_2D, g_tex[g_tex_i]);
    if (u1 >= u0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, u0, w, u1 - u0 + 1, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, g_pix + (size_t)u0 * w);
    MIDE(g_st.filas_sum += u1 >= u0 ? u1 - u0 + 1 : 0;)
    // píxel a píxel: 640x480 llena el panel; 320x200 al doble, centrado (bandas de 40 líneas)
    int k = (w <= 320 && h <= 240) ? 2 : 1, dw = w * k, dh = h * k, dx = (640 - dw) / 2, dy = (480 - dh) / 2;
    const GLfloat x0 = 2.0f * dx / 640 - 1, x1 = 2.0f * (dx + dw) / 640 - 1;
    const GLfloat yy0 = 1 - 2.0f * dy / 480, yy1 = 1 - 2.0f * (dy + dh) / 480;
    const GLfloat u1f = w / 640.0f, v1f = h / 480.0f;
    const GLfloat quad[] = {x0, yy0, 0, 0, x1, yy0, u1f, 0, x0, yy1, 0, v1f, x1, yy1, u1f, v1f};
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, quad + 2);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    MIDE(double t1 = now_ms();)
    SDL_GL_SwapWindow(g_win);
    g_tex_i = (g_tex_i + 1) % 3;
#ifdef RG35XX_TRAZA
    g_st.presentados++;
    g_st.conv_sum += t1 - t0;
    g_st.conv_max = std::max(g_st.conv_max, t1 - t0);
    double t2 = now_ms();
    g_st.swap_sum += t2 - t1;
    if (g_t_entrada > 0 && y1 >= 0) {   // la primera imagen distinta tras una pulsación: ya está en el panel
        double r = t2 - g_t_entrada;
        g_st.resp_sum += r; g_st.resp_max = std::max(g_st.resp_max, r); g_st.resp_n++;
        g_t_entrada = 0;
    }
#endif
    return true;
}

#ifdef RG35XX_TRAZA
// captura: la última imagen presentada, RGB565 crudo de w x h (el nombre lleva el tamaño)
void captura(const std::string &prefijo) {
    std::string p = prefijo + "-" + std::to_string(g_scr_w) + "x" + std::to_string(g_scr_h) + ".raw";
    if (FILE *f = std::fopen(p.c_str(), "wb")) { std::fwrite(g_pix, 2, (size_t)g_scr_w * g_scr_h, f); std::fclose(f); }
}
#endif

// ---------------------------------------------------------------- entrada

void tecla(bool down, u32 scan, bool ext) {
    MIDE(if (down) g_t_entrada = now_ms();)
    InEvent e{down ? InKind::KeyDown : InKind::KeyUp};
    e.scan = scan;
    e.ext = ext;
    display().push(e);
}

int g_mx = 320, g_my = 240;   // ratón virtual (píxeles de la pantalla del juego)
void raton(InKind k, int x, int y, int boton = 0) {
    g_mx = std::max(0, std::min(g_scr_w - 1, x));
    g_my = std::max(0, std::min(g_scr_h - 1, y));
    MIDE(if (k != InKind::MouseMove) g_t_entrada = now_ms();)
    InEvent e{k};
    e.x = g_mx; e.y = g_my; e.button = boton;
    display().push(e);
}

// Los botones. En los menús (las ventanas de la biblioteca de Dinamic, menus.cpp) la cruceta salta de botón en botón
// llevando el ratón, A pulsa el botón bajo el ratón (si no hay ninguno, Intro) y B el de volver de la pantalla (si no
// hay, Esc). Sin botones a la vista, la cruceta son los cursores. El joystick del puerto de juegos (dos.cpp) lleva
// siempre la cruceta y A/B como botones 1 y 2: en el partido (320x200) la cruceta y A solo van al joystick. X alterna
// el ratón libre (la cruceta mueve el ratón, cada vez más deprisa; A = clic).
bool g_raton_libre = false;
struct Pad { bool b[32] = {}; double desde[4] = {}, repite[4] = {}; bool tecla[32] = {}, clic[32] = {}; int vuelve_x[32], vuelve_y[32]; u32 sc[32]; } g_pad;
enum { B_A = 0, B_B = 1, B_X = 2, B_Y = 3, B_L = 4, B_R = 5, B_SELECT = 8, B_START = 9, B_UP = 13, B_DOWN = 14, B_LEFT = 15, B_RIGHT = 16 };
constexpr u32 SC_CURSOR[4] = {0x48, 0x50, 0x4B, 0x4D};
void dos_joystick_pad() {
    u32 j = 0;
    // (lo que se manda como tecla a un menú de nombres del partido no va al joystick: A, al elegir el lanzador, no
    // empieza a cargar el disparo)
    for (int i = 0; i < 4; i++) if (g_pad.b[B_UP + i] && !g_pad.tecla[B_UP + i]) j |= 1u << i;
    if (g_pad.b[B_A] && !g_pad.tecla[B_A]) j |= 0x10;
    if (g_pad.b[B_B]) j |= 0x20;
    dos_joystick(j);
}
bool partido() { return g_scr_w <= 320; }

// Teclas que se escriben solas (cambiar el nombre de un texto): una cada 8 ms, para que el búfer de la BIOS (16) no se
// llene y el editor las vaya leyendo
struct Tecleo { u32 sc; bool down; };
std::deque<Tecleo> g_teclear;
std::string g_texto_esperado;   // el texto que quedará al acabar de escribir lo que hay en g_teclear
double g_teclear_t = 0;
void teclear_tick(double t) {
    if (g_teclear.empty() || t - g_teclear_t < 8) return;
    g_teclear_t = t;
    Tecleo k = g_teclear.front();
    g_teclear.pop_front();
    tecla(k.down, k.sc, false);
}
void teclear(u32 sc) { g_teclear.push_back({sc, true}); g_teclear.push_back({sc, false}); }
// L/R con un texto abierto: borrarlo y escribir el nombre anterior o siguiente de la lista (menus_texto)
bool cambiar_nombre(int paso) {
    std::string actual, nuevo;
    if (!menus_texto(paso, actual, nuevo)) return false;
    static const u8 LETRA[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    if (!g_teclear.empty()) actual = g_texto_esperado;
    g_teclear.push_back({0x2A, true});   // mayúsculas
    for (size_t i = 0; i < actual.size(); i++) teclear(0x0E);
    for (char c : nuevo) {
        char u = (char)std::toupper((unsigned char)c);
        if (u >= 'A' && u <= 'Z') teclear(LETRA[u - 'A']);
        else if (u == ' ') teclear(0x39);
    }
    g_teclear.push_back({0x2A, false});
    g_texto_esperado = nuevo;
    return true;
}

// la cruceta en un menú: el ratón al centro del botón siguiente en esa dirección
bool saltar(int d) {
    std::vector<Boton> v = menus_botones(!partido());
    if (v.empty()) return false;
    if (const Boton *b = menus_siguiente(v, g_mx, g_my, d)) raton(InKind::MouseMove, b->x + b->w / 2, b->y + b->h / 2);
    return true;
}

void boton(int b, bool down) {
#ifdef RG35XX_TRAZA
    static const bool traza = env("PCF7_STATS") != nullptr;
#else
    constexpr bool traza = false;
#endif
    if (traza) plog("botón %d %s (ratón libre %d, en %d,%d)", b, down ? "pulsado" : "suelto", g_raton_libre, g_mx, g_my);
    if (b < 0 || b >= 32) return;
    g_pad.b[b] = down;
    dos_joystick_pad();
    if (b == B_X && down) { g_raton_libre = !g_raton_libre; plog("ratón libre: %s", g_raton_libre ? "sí" : "no"); return; }
    if (b >= B_UP && b <= B_RIGHT) {
        int d = b - B_UP;
        if (down) {
            g_pad.desde[d] = now_ms();
            g_pad.repite[d] = g_pad.desde[d] + 400;
            if (g_raton_libre || saltar(d)) return;
            bool lista = partido() && menus_lista();   // un menú de nombres del partido: arriba/abajo, cursores sin E0
            if (partido() && !(lista && d < 2)) return;
            g_pad.tecla[b] = true;
            g_pad.sc[b] = SC_CURSOR[d] | (lista ? 0 : 0x100);
            tecla(true, SC_CURSOR[d], !lista);
            dos_joystick_pad();
        } else if (g_pad.tecla[b]) { g_pad.tecla[b] = false; tecla(false, g_pad.sc[b] & 0xFF, g_pad.sc[b] >> 8); }
        return;
    }
    if (!down) {   // se suelta lo que se pulsó (y el ratón vuelve adonde estaba si se fue a una flecha)
        if (g_pad.clic[b]) raton(InKind::MouseUp, g_mx, g_my);
        if (g_pad.clic[b] && g_pad.vuelve_x[b] >= 0) raton(InKind::MouseMove, g_pad.vuelve_x[b], g_pad.vuelve_y[b]);
        if (g_pad.tecla[b]) tecla(false, g_pad.sc[b] & 0xFF, g_pad.sc[b] >> 8);
        g_pad.clic[b] = g_pad.tecla[b] = false;
        return;
    }
    auto pulsar_tecla = [&](u32 sc, bool ext) { g_pad.tecla[b] = true; g_pad.sc[b] = sc | (ext ? 0x100 : 0); tecla(true, sc, ext); };
    auto clic = [&](int x, int y, bool volver) {
        g_pad.vuelve_x[b] = volver ? g_mx : -1; g_pad.vuelve_y[b] = g_my;
        if (x != g_mx || y != g_my) raton(InKind::MouseMove, x, y);
        g_pad.clic[b] = true;
        raton(InKind::MouseDown, x, y);
    };
    std::vector<Boton> v = menus_botones(!partido());
    bool juego = v.empty() && partido() && !g_raton_libre;   // en el partido: el joystick (y las teclas de START/SELECT)
    if (b == B_A) {
        const Boton *sobre = menus_bajo(v, g_mx, g_my);
        if (traza && sobre) plog("A sobre el botón h=%08x en %d,%d de %dx%d", sobre->img, sobre->x, sobre->y, sobre->w, sobre->h);
        if (g_raton_libre || sobre) clic(g_mx, g_my, false);
        else if (!juego) pulsar_tecla(0x1C, false);
        else if (menus_lista()) { pulsar_tecla(0x1C, false); dos_joystick_pad(); }   // elegir en un menú de nombres
    } else if (b == B_B) {
        bool solo_mover = false;
        if (const Boton *vb = menus_volver(v, solo_mover)) {
            if (traza) plog("B: volver h=%08x en %d,%d%s", vb->img, vb->x, vb->y, solo_mover ? " (solo el ratón)" : "");
            if (solo_mover) raton(InKind::MouseMove, vb->x + vb->w / 2, vb->y + vb->h / 2);
            else clic(vb->x + vb->w / 2, vb->y + vb->h / 2, false);
        } else if (!juego) pulsar_tecla(0x01, false);
    } else if (b == B_L || b == B_R) {   // un texto abierto: el nombre anterior/siguiente; si no, la barra más cercana
        if (cambiar_nombre(b == B_L ? -1 : 1)) return;
        const Boton *menos, *mas;
        if (menus_flechas(v, g_mx, g_my, menos, mas)) { const Boton *f = b == B_L ? menos : mas; clic(f->x + f->w / 2, f->y + f->h / 2, true); }
        else if (!juego) pulsar_tecla(b == B_L ? 0x49 : 0x51, true);
    } else if (b == B_START) pulsar_tecla(juego ? 0x01 : 0x1C, false);   // en el partido, Esc (la pausa)
}

void pad_tick(double dt) {
    double t = now_ms();
    teclear_tick(t);
    if (!g_raton_libre) {   // la cruceta mantenida en un menú: un salto más cada 110 ms tras 400 ms
        for (int i = 0; i < 4; i++)
            if (g_pad.b[B_UP + i] && !g_pad.tecla[B_UP + i] && t >= g_pad.repite[i]) { g_pad.repite[i] = t + 110; saltar(i); }
        return;
    }
    // ratón libre: la cruceta lo mueve, cada vez más deprisa
    int dx = 0, dy = 0;
    double v = 0;
    for (int i = 0; i < 4; i++) {
        if (!g_pad.b[B_UP + i]) continue;
        double held = t - g_pad.desde[i];
        v = std::max(v, std::min(600.0, 120.0 + held * 0.6));   // píxeles por segundo
        if (i == 0) dy = -1; else if (i == 1) dy = 1; else if (i == 2) dx = -1; else dx = 1;
    }
    if (!dx && !dy) return;
    static double fx = 0, fy = 0;
    fx += dx * v * dt / 1000; fy += dy * v * dt / 1000;
    int mx = (int)fx, my = (int)fy;
    fx -= mx; fy -= my;
    if (mx || my) raton(InKind::MouseMove, g_mx + mx, g_my + my);
}

#ifdef RG35XX_TRAZA   // las pruebas (PCF7_SCRIPT, PCF7_SHOT, PCF7_STATS): no van en el programa de verdad
// ---------------------------------------------------------------- guion de pruebas

struct Paso { u32 at; std::string op; int a = 0, b = 0; };
std::vector<Paso> g_guion;
size_t g_guion_i = 0;
std::string g_shot;
u32 g_shot_ms = 0, g_next_shot = 0;

void guion_leer(const char *s) {
    std::stringstream ss(s ? s : "");
    std::string item;
    while (std::getline(ss, item, ';')) {
        std::stringstream is(item);
        std::string t, op, a, b;
        std::getline(is, t, ':'); std::getline(is, op, ':'); std::getline(is, a, ':'); std::getline(is, b, ':');
        if (!t.empty() && !op.empty()) g_guion.push_back({(u32)std::atoi(t.c_str()), op, std::atoi(a.c_str()), std::atoi(b.c_str())});
    }
}

void guion_paso(const Paso &p) {
    plog("guion: %s %d %d", p.op.c_str(), p.a, p.b);
    if (p.op == "click") { raton(InKind::MouseMove, p.a, p.b); raton(InKind::MouseDown, p.a, p.b); raton(InKind::MouseUp, p.a, p.b); }
    else if (p.op == "move") raton(InKind::MouseMove, p.a, p.b);
    else if (p.op == "down") { raton(InKind::MouseMove, p.a, p.b); raton(InKind::MouseDown, p.a, p.b); }
    else if (p.op == "up") { raton(InKind::MouseMove, p.a, p.b); raton(InKind::MouseUp, p.a, p.b); }
    else if (p.op == "key") { tecla(true, (u32)p.b, false); tecla(false, (u32)p.b, false); }
    else if (p.op == "keydown" || p.op == "keyup") tecla(p.op == "keydown", (u32)p.b, false);
    else if (p.op == "shot") captura(g_shot + "paso" + std::to_string(p.a));
    else if (p.op == "pad") { boton(p.a, true); boton(p.a, false); }   // un botón del mando (pulsar y soltar)
}

// ---------------------------------------------------------------- pila del hilo del juego

constexpr u8 PINTURA = 0xA5;
size_t pila_usada() {   // la pila crece hacia abajo: lo que ya no lleva la pintura desde el fondo
    if (!g_pila) return 0;
    size_t i = 4096;   // la primera página es la de guarda
    while (i < g_pila_n && g_pila[i] == PINTURA) i++;
    return g_pila_n - i;
}

void stats_tick() {
    static const bool on = env("PCF7_STATS") != nullptr;
    if (!on) return;
    double t = now_ms();
    if (!g_st.desde) { g_st.desde = t; return; }
    if (t - g_st.desde < 10000) return;
    double s = (t - g_st.desde) / 1000;
    plog("stats: %.1f imágenes/s (%.0f filas subidas de media), conversión+subida %.2f ms (máx %.2f), swap %.2f ms; "
         "respuesta a la entrada %.0f ms de media (máx %.0f, %u pulsaciones); pila %zu KB de %zu",
         g_st.presentados / s, g_st.presentados ? (double)g_st.filas_sum / g_st.presentados : 0,
         g_st.presentados ? g_st.conv_sum / g_st.presentados : 0, g_st.conv_max, g_st.presentados ? g_st.swap_sum / g_st.presentados : 0,
         g_st.resp_n ? g_st.resp_sum / g_st.resp_n : 0, g_st.resp_max, g_st.resp_n, pila_usada() >> 10, g_pila_n >> 10);
    u32 f = g_st.frames_juego;
    g_st = Stats{};
    g_st.desde = t;
    g_st.ult_frame = f;
}

#endif

// El siguiente programa (FUTBOL4.EXE: el estado de COMFILE.DAT) en el mismo proceso: execv del hermano
[[noreturn]] void exec_programa(const std::string &prog) {
    std::string path = g_exe_dir + (prog == "pcfutbol" ? std::string(JUEGO_ID) : std::string(JUEGO_ID) + "-" + prog);
    plog("lanzador: %s", path.c_str());
    setenv("PCF7_RELAUNCHED", "1", 1);
    unsetenv("PCF7_SCRIPT");
    std::string key = "PCF7_SCRIPT_" + prog;
    for (auto &c : key) c = (char)std::toupper((unsigned char)c);
    if (const char *sc = std::getenv(key.c_str())) { setenv("PCF7_SCRIPT", sc, 1); unsetenv(key.c_str()); }
    char *av[] = {(char *)path.c_str(), nullptr};
    execv(path.c_str(), av);
    fallo("lanzador: no se puede ejecutar %s", path.c_str());
    std::_Exit(1);
}

}  // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++)   // --name=NOMBRE: el nombre por defecto de los textos (menus.cpp; pasa a los demás programas)
        if (!std::strncmp(argv[i], "--name=", 7) && argv[i][7]) setenv("PCF7_NOMBRE", argv[i] + 7, 1);
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    g_exe_dir = n > 0 ? std::string(buf, (size_t)n) : std::string("./x");
    g_exe_dir.resize(g_exe_dir.find_last_of('/') + 1);
    // todo junto al programa: la instalación (solo lectura) y la capa donde el juego escribe
    if (!env("PCF7_WORK")) setenv("PCF7_WORK", g_exe_dir.c_str(), 1);
    if (!env("PCF7_GAME")) setenv("PCF7_GAME", (g_exe_dir + JUEGO_CARPETA).c_str(), 1);
    if (!env("PCF7_ESCRITURA")) setenv("PCF7_ESCRITURA", (g_exe_dir + "saves").c_str(), 1);
    mkdir(env("PCF7_ESCRITURA"), 0755);

    struct sigaction sa{};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int sg : {SIGSEGV, SIGBUS, SIGILL, SIGFPE}) sigaction(sg, &sa, nullptr);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
#ifdef RG35XX_TRAZA
    guion_leer(env("PCF7_SCRIPT"));
    if (env("PCF7_SHOT")) g_shot = env("PCF7_SHOT");
    g_shot_ms = env("PCF7_SHOT_MS") ? (u32)std::atoi(env("PCF7_SHOT_MS")) : 0;
    g_next_shot = g_shot_ms;
    u32 timeout = env("PCF7_TIMEOUT") ? (u32)(std::atof(env("PCF7_TIMEOUT")) * 1000) : 0;
#endif

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) != 0) { fallo("SDL_Init: %s", SDL_GetError()); return 1; }
    if (!gl_init()) return 1;
    SDL_Joystick *joy = SDL_NumJoysticks() > 0 ? SDL_JoystickOpen(0) : nullptr;
    plog("mando: %s", joy ? SDL_JoystickName(joy) : "(ninguno)");

    // el hilo del juego, con su pila (pintada con PCF7_STATS, en las pruebas, para medir cuánta usa)
    g_pila_n = (size_t)(env("PCF7_PILA_KB") ? std::atoi(env("PCF7_PILA_KB")) : PILA_KB) << 10;
    void *pila = mmap(nullptr, g_pila_n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (pila == MAP_FAILED) { fallo("sin memoria para la pila"); return 1; }
#ifdef RG35XX_TRAZA
    if (env("PCF7_STATS")) { g_pila = (u8 *)pila; std::memset(g_pila, PINTURA, g_pila_n); }
#endif
    mprotect(pila, 4096, PROT_NONE);   // página de guarda: un desbordamiento es un fallo, no memoria pisada
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstack(&at, pila, g_pila_n);
    pthread_t th;
    if (pthread_create(&th, &at, game_thread, nullptr) != 0) { fallo("no se puede crear el hilo del juego"); return 1; }

    double ult = now_ms();
    bool pedido_fin = false;
    double t_fin = 0;
    while (!g_game_done) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) g_quit = true;
            else if (ev.type == SDL_JOYBUTTONDOWN || ev.type == SDL_JOYBUTTONUP) boton(ev.jbutton.button, ev.type == SDL_JOYBUTTONDOWN);
        }
#ifdef RG35XX_TRAZA
        u32 now = ticks_ms();
        if (timeout && now > timeout) g_quit = true;
        while (g_guion_i < g_guion.size() && g_guion[g_guion_i].at <= now) guion_paso(g_guion[g_guion_i++]);
#endif
        if (g_quit && !pedido_fin) { pedido_fin = true; t_fin = now_ms(); display().push(InEvent{InKind::Quit}); plog("fin pedido (SIGTERM)"); }
        double t = now_ms();
        pad_tick(t - ult);
        ult = t;
        if (!presentar(false)) {   // sin imagen nueva: se espera a la siguiente (vga.cpp avisa) o 8 ms (el mando)
            Display &d = display();
            std::unique_lock<std::mutex> lk(d.mx);
            d.frame_cv.wait_for(lk, std::chrono::milliseconds(8), [&] { return d.screen.frame != g_ult_frame; });
        }
#ifdef RG35XX_TRAZA
        if (g_shot_ms && now >= g_next_shot) { captura(g_shot + std::to_string(g_next_shot)); g_next_shot += g_shot_ms; }
        stats_tick();
#endif
        if (pedido_fin && now_ms() - t_fin > 3000) { plog("el juego no termina: se sale igual"); break; }
    }
#ifdef RG35XX_TRAZA
    if (!g_shot.empty()) captura(g_shot + "final");
    if (env("PCF7_STATS")) plog("pila del juego: %zu KB usados de %zu", pila_usada() >> 10, g_pila_n >> 10);
#endif
    if (!g_imagen_error.empty()) fallo("%s no puede arrancar: %s", JUEGO_NOMBRE, g_imagen_error.c_str());
    negro();   // el panel en negro: ni la última imagen ni nada al volver a MinUI o al pasar al siguiente programa
    glFinish();
    std::string sig = g_game_done && !g_quit ? dos_siguiente() : "";
    SDL_GL_DeleteContext(g_ctx);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    if (!sig.empty()) exec_programa(sig);
    // MiaUI enseña una ventana de error con cualquier código distinto de 0: 0 si el juego ha terminado él solo (su
    // propio código, el 3 de PC Fútbol, no significa nada) o por SIGTERM; el de run_game solo si ha fallado (sin
    // datos, un DllMain, FatalAppExit). Un fallo grave sale por on_fault con su señal.
    std::_Exit(g_quit || g_salida_programa ? 0 : g_rc);
}
