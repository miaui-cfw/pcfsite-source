// PCF7 — RG35XX: los menús de PC Fútbol 4.0 con la cruceta.
//
// Los cuatro programas comparten la biblioteca de ventanas de Dinamic. Su rutina de ventana (la que atiende el ratón
// sobre los botones; lift.py le pone a la entrada rg_ventana(ventana, cima) con PCF7_RG35XX=1) recibe cada vuelta del bucle
// del juego las ventanas activas. Una ventana: +0 x, +4 y, +8 ancho, +0xC alto, +0x2C el primer botón. Un botón
// (lista enlazada, +0 el siguiente): +4 x, +8 y (en la ventana), +0xC ancho, +0x10 alto, +0x1C tipo (&7: 1 caja con
// texto, 2 imagen, 3 dibujado por el juego), +0x20 comportamiento (1 radio, 2 interruptor, 4 pulsador), +0x24 estado
// (&0xF: 1 normal, 2 pulsado, 3 bajo el ratón, 4 desactivado), +0x38 las imágenes (tipo 2: normal, pulsada, bajo el
// ratón; registros de 0x1C bytes: +0xC filas, +0x10 ancho en grupos de 8 píxeles), +0x40 identificador.
//
// El anfitrión lee las listas de las ventanas que el juego atiende (en MEM, sin tocar al juego) y lleva el ratón al botón
// que toca: la cruceta salta entre botones, A pulsa el que está bajo el ratón, B el de volver de la pantalla. Las ventanas
// abiertas forman una pila (la variable de la de arriba, que lift.py pasa con la ventana; +0x38 la de debajo): en las
// pantallas que solo atienden los botones al pulsar el ratón, la de arriba.
#include "menus.h"
#include "plat.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>

u32 ticks_ms();   // kernel32.cpp

namespace {

// la memoria del juego leída desde el anfitrión: solo el montón (nunca la memoria baja ni la VGA, que tienen efectos)
u32 m32(u32 a) {
    if (a < 0x100000u || a > MEMSZ - 4) return 0;
    u32 v;
    std::memcpy(&v, MEM + a, 4);
    return v;
}
bool valida(u32 a) { return a >= 0x100000u && a <= MEMSZ - 0x60; }

struct Vista { std::atomic<u32> w{0}, t{0}, h{0}; };   // ventana, cuándo la atendió el juego y su huella entonces
Vista g_vistas[8];
std::atomic<u32> g_cima{0};   // dónde está la variable de la ventana de arriba

// una huella de la ventana (cuántos botones y dónde): una lista nueva o cambiada (con RG35XX_TRAZA se anota)
u32 huella(u32 w) {
    u32 h = 2166136261u;
    auto mezcla = [&](u32 v) { h = (h ^ v) * 16777619u; };
    mezcla(m32(w)); mezcla(m32(w + 4));
    int n = 0;
    for (u32 b = m32(w + 0x2C); valida(b) && n < 256; b = m32(b), n++) { mezcla(m32(b + 4)); mezcla(m32(b + 8)); mezcla(m32(b + 0xC)); }
    return h;
}

// suma FNV-1a de la imagen normal de un botón (tipos 2 y 3: +0x38 apunta a sus imágenes; registros de 0x1C bytes con
// +8 ancho, +0xC alto, +0x10 bytes por fila de un plano, +0x14 planos, +0x18 los píxeles). Reconoce un botón en
// cualquier pantalla y partida (los de volver, menus_volver). 0: no tiene imagen
u32 imagen_huella(u32 b) {
    u32 t = m32(b + 0x1C) & 7, img = m32(b + 0x38);
    if ((t != 2 && t != 3) || !valida(img)) return 0;
    int w = (int)m32(img + 8), h = (int)m32(img + 0xC), bw = (int)m32(img + 0x10), pl = (int)m32(img + 0x14);
    if (std::abs(w - (int)m32(b + 0xC)) > 8 || std::abs(h - (int)m32(b + 0x10)) > 8 || bw * 8 < w || bw * 8 > w + 16 || pl < 1 || pl > 8) return 0;
    u32 n = (u32)(h * bw * pl), p = m32(img + 0x18);
    if (!valida(p) || p + n > MEMSZ) return 0;
    u32 hh = 2166136261u;
    for (u32 i = 0; i < n; i++) hh = (hh ^ MEM[p + i]) * 16777619u;
    return hh;
}

// el rótulo de un botón de texto (tipo 1: +0x38 apunta a su texto; 0x0C y el byte siguiente cambian el color, como la
// letra en rojo de la tecla rápida: se quitan)
void rotulo(u32 b, char *t, size_t n) {
    t[0] = 0;
    u32 p = m32(b + 0x38);
    if ((m32(b + 0x1C) & 7) != 1 || !valida(p)) return;
    size_t i = 0;
    u32 k = 0;
    for (; k < 64 && MEM[p + k]; k++) {
        u8 c = MEM[p + k];
        if (c == 0x0C) { k++; continue; }
        if (c < 32 || c == 0xFF || i + 1 >= n) { i = 0; break; }
        t[i++] = (char)c;
    }
    if (MEM[p + k] != 0) i = 0;   // solo un texto terminado
    t[i] = 0;
}

#ifdef RG35XX_TRAZA
void volcar(u32 w) {
    plog("menús: ventana %x en %d,%d de %dx%d", w, (int)m32(w), (int)m32(w + 4), (int)m32(w + 8), (int)m32(w + 0xC));
    int n = 0;
    for (u32 b = m32(w + 0x2C); valida(b) && n < 256; b = m32(b), n++)
    {
        char t[24];
        rotulo(b, t, sizeof t);
        std::string crudo;   // (un botón de texto sin rótulo legible: sus primeros bytes)
        if ((m32(b + 0x1C) & 7) == 1 && !t[0] && valida(m32(b + 0x38)))
            for (int i = 0; i < 32; i += 4) { char x[12]; std::snprintf(x, sizeof x, " %08x", m32(m32(b + 0x38) + i)); crudo += x; }
        plog("menús:   %d,%d %dx%d tipo %x comp %x estado %x h=%08x %s%s", (int)m32(b + 4), (int)m32(b + 8), (int)m32(b + 0xC),
             (int)m32(b + 0x10), m32(b + 0x1C), m32(b + 0x20), m32(b + 0x24), imagen_huella(b), t, crudo.c_str());
    }
}
#endif

}  // namespace

extern "C" void rg_ventana(u32 w, u32 cima) {
    u32 t = ticks_ms(), h = huella(w);
    g_cima.store(cima, std::memory_order_relaxed);
    int i = 0, libre = 0;
    for (; i < 8 && g_vistas[i].w.load(std::memory_order_relaxed) != w; i++)
        if (g_vistas[i].t.load(std::memory_order_relaxed) < g_vistas[libre].t.load(std::memory_order_relaxed)) libre = i;
    if (i == 8) { i = libre; g_vistas[i].w.store(w, std::memory_order_relaxed); g_vistas[i].h.store(0, std::memory_order_relaxed); }
#ifdef RG35XX_TRAZA
    if (g_vistas[i].h.load(std::memory_order_relaxed) != h && valida(m32(w + 0x2C))) volcar(w);
#endif
    g_vistas[i].h.store(h, std::memory_order_relaxed);
    g_vistas[i].t.store(t, std::memory_order_relaxed);
}

// Los nombres que reciben los textos que el juego pide vacíos, por orden: el jugador 1 MIAU, el 2 ROBINSON… (el primero
// lo cambia PCF7_NOMBRE, de --name=). Mientras el texto está abierto, L/R pasan al anterior o al siguiente
namespace {
const char *const NOMBRES[] = {"MIAU", "ROBINSON", "ANDONI", "ARSENIO", "VALDANO", "CLEMENTE", "MENDOZA", "CRUYFF",
                               "CAMACHO", "LIENY", "LENDOIRO", "GIL", "ROIG", "LOPERA", "DINAMIC", "DAVID"};
constexpr int N_NOMBRES = sizeof NOMBRES / sizeof NOMBRES[0];
std::string nombre(int i) {
    const char *n = std::getenv("PCF7_NOMBRE");
    return i == 0 && n && *n ? std::string(n) : std::string(NOMBRES[i]);
}
struct Sitio { u32 ret; int n; };   // cada texto del juego (quién llama al editor): cuántos nombres ha dado
std::vector<Sitio> g_sitios;
std::atomic<u32> g_texto{0};   // el texto abierto (0: ninguno)
u32 g_texto_max = 0;
std::atomic<int> g_texto_i{0};
}  // namespace

// El editor de una línea empieza: si el texto llega vacío, el nombre que toca. Cada texto lleva su cuenta (los
// jugadores 1, 2, 3… de una pantalla piden en el mismo sitio) mientras dura el programa (salir de esa pantalla vuelve al
// menú principal, otro programa: la liga siguiente empieza otra vez por MIAU). Sin teclado: A (Intro) lo acepta. Las
// claves del Promanager también lo reciben (MIAU)
extern "C" void rg_texto(u32 texto, u32 max, u32 ret) {
    if (!valida(texto)) return;
    g_texto_max = std::min(max, 32u);
    if (MEM[texto] == 0) {
        Sitio *st = nullptr;
        for (auto &x : g_sitios) if (x.ret == ret) st = &x;
        if (!st) { g_sitios.push_back({ret, 0}); st = &g_sitios.back(); }
        int i = st->n++ % N_NOMBRES;
        std::string s = nombre(i);
        u32 k = 0;
        for (; k < s.size() && k < g_texto_max; k++) MEM[texto + k] = (u8)s[k];
        MEM[texto + k] = 0;
        g_texto_i.store(i, std::memory_order_relaxed);
        plog("menús: texto vacío (llamado desde %x): «%s»", ret, (const char *)MEM + texto);
    } else g_texto_i.store(-1, std::memory_order_relaxed);
    g_texto.store(texto, std::memory_order_release);
}

extern "C" void rg_texto_fin() { g_texto.store(0, std::memory_order_release); }

// Los menús de nombres del partido (el lanzador de un penalti, la lista de lanzadores) leen solo el teclado
std::atomic<bool> g_lista{false};
extern "C" void rg_lista(u32 abierta) { g_lista.store(abierta != 0, std::memory_order_release); }
bool menus_lista() { return g_lista.load(std::memory_order_acquire); }

bool menus_texto(int paso, std::string &actual, std::string &nuevo) {
    u32 t = g_texto.load(std::memory_order_acquire);
    if (!t) return false;
    actual.clear();
    for (u32 k = 0; k < g_texto_max && MEM[t + k]; k++) actual += (char)MEM[t + k];
    int i = g_texto_i.load(std::memory_order_relaxed);
    i = i < 0 ? (paso > 0 ? 0 : N_NOMBRES - 1) : (i + paso + N_NOMBRES) % N_NOMBRES;
    g_texto_i.store(i, std::memory_order_relaxed);
    nuevo = nombre(i).substr(0, g_texto_max);
    return true;
}

// Las ventanas activas: las que el juego ha atendido hace nada (y las que atendió a la vez). Si no ha atendido ninguna
// (una pantalla que solo mira los botones al pulsar, o el partido) y se permite: la de más arriba de la pila que tenga
// botones, si el juego ya la atendió con esos mismos botones (no la lista de una pantalla que aún no ha empezado)
std::vector<Boton> menus_botones(bool cima) {
    std::vector<Boton> v;
    std::vector<u32> ws;
    u32 ult = 0, ahora = ticks_ms();
    for (auto &s : g_vistas) ult = std::max(ult, s.t.load(std::memory_order_relaxed));
    if (ult && ahora - ult <= 500)
        for (auto &s : g_vistas) {
            u32 w = s.w.load(std::memory_order_relaxed);
            if (valida(w) && ult - s.t.load(std::memory_order_relaxed) <= 250) ws.push_back(w);
        }
    if (ws.empty() && cima) {
        u32 w = m32(g_cima.load(std::memory_order_relaxed));
        for (int n = 0; valida(w) && n < 8 && ws.empty(); n++, w = m32(w + 0x38))
            for (auto &s : g_vistas)
                if (s.w.load(std::memory_order_relaxed) == w && valida(m32(w + 0x2C)) && s.h.load(std::memory_order_relaxed) == huella(w)) ws.push_back(w);
    }
    for (u32 w : ws) {
        int wx = (int)m32(w), wy = (int)m32(w + 4);
        int n = 0;
        for (u32 b = m32(w + 0x2C); valida(b) && n < 256; b = m32(b), n++) {
            Boton o;
            o.dir = b;
            o.x = wx + (int)m32(b + 4); o.y = wy + (int)m32(b + 8);
            o.w = (int)m32(b + 0xC); o.h = (int)m32(b + 0x10);
            o.tipo = m32(b + 0x1C) & 7;
            o.estado = m32(b + 0x24) & 0xF;
            o.id = m32(b + 0x40);
            o.comp = m32(b + 0x20);
            o.img = imagen_huella(b);
            rotulo(b, o.texto, sizeof o.texto);
            if (o.w < 3 || o.h < 3 || o.w > 640 || o.h > 480 || o.estado == 4) continue;
            v.push_back(o);
        }
    }
    return v;
}

const Boton *menus_bajo(const std::vector<Boton> &v, int x, int y) {
    const Boton *r = nullptr;
    for (auto &b : v)   // el más pequeño que contiene el punto (como el juego: x hasta w-2, y hasta h-1)
        if (x >= b.x && x <= b.x + b.w - 2 && y >= b.y && y <= b.y + b.h - 1 && (!r || b.w * b.h < r->w * r->h)) r = &b;
    return r;
}

// El botón siguiente en una dirección (0 arriba, 1 abajo, 2 izquierda, 3 derecha), como el FocusFinder de Android: gana
// el que está «en el haz» (se solapa en el otro eje) y más cerca; si no hay ninguno, el de menor 13·mayor² + menor²
const Boton *menus_siguiente(const std::vector<Boton> &v, int x, int y, int dir) {
    const Boton *cur = menus_bajo(v, x, y);
    int x0 = cur ? cur->x : x, y0 = cur ? cur->y : y, x1 = cur ? cur->x + cur->w : x + 1, y1 = cur ? cur->y + cur->h : y + 1;
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0;
    const Boton *mejor = nullptr;
    bool mejor_haz = false;
    double mejor_d = 1e18, mejor_m = 1e18;
    for (auto &b : v) {
        if (&b == cur) continue;
        double bx = b.x + b.w / 2.0, by = b.y + b.h / 2.0;
        double mayor, menor;
        bool haz;
        // candidato (como Android): del todo o en parte más allá en esa dirección, y su borde lejano más allá
        int bx0 = b.x, by0 = b.y, bx1 = b.x + b.w, by1 = b.y + b.h;
        bool cand = dir == 0 ? (y1 > by1 || y0 >= by1) && y0 > by0 : dir == 1 ? (y0 < by0 || y1 <= by0) && y1 < by1
                  : dir == 2 ? (x1 > bx1 || x0 >= bx1) && x0 > bx0 : (x0 < bx0 || x1 <= bx0) && x1 < bx1;
        if (!cand) continue;
        if (dir < 2) {
            mayor = dir == 0 ? y0 - (b.y + b.h) : b.y - y1;
            menor = std::fabs(bx - cx);
            haz = b.x < x1 && b.x + b.w > x0;
        } else {
            mayor = dir == 2 ? x0 - (b.x + b.w) : b.x - x1;
            menor = std::fabs(by - cy);
            haz = b.y < y1 && b.y + b.h > y0;
        }
        mayor = std::max(0.0, mayor);
        // fuera del haz, solo dentro de un cono: de centro a centro, no más del doble de lejos de lado que hacia delante
        double delante = dir == 0 ? cy - by : dir == 1 ? by - cy : dir == 2 ? cx - bx : bx - cx;
        if (!haz && menor > 2 * delante) continue;
        double d = haz ? mayor : 13 * mayor * mayor + menor * menor;
        bool gana;
        if (haz != mejor_haz && mejor) gana = haz;
        else gana = d < mejor_d || (d == mejor_d && menor < mejor_m);
        if (!mejor || gana) { mejor = &b; mejor_haz = haz; mejor_d = d; mejor_m = menor; }
    }
    if (!mejor && !cur)   // el ratón no está en ningún botón y no hay nada en esa dirección: el más cercano
        for (auto &b : v) {
            double d = std::hypot(b.x + b.w / 2.0 - cx, b.y + b.h / 2.0 - cy);
            if (d < mejor_d) { mejor = &b; mejor_d = d; }
        }
    return mejor;
}

// Los botones de volver de las pantallas (la huella de su imagen normal, imagen_huella): B los pulsa. El «Salir» del
// menú principal (que cierra el juego) solo recibe el ratón: B no sale nunca, A confirma
namespace {
struct Volver { u32 h; bool solo_mover; };
const Volver VOLVER[] = {
    {0x355315a5u, true},    // pcf4: Salir (menú principal)
    {0x2769038au, false},   // pcf4: Volver (base de datos)
    {0xbdece459u, false},   // pcmanag: Volver (equipo y nombre)
    {0xd2c09456u, true},    // pcmanag: Menú principal (la oficina de la liga: sale de ella)
    {0x257496c1u, false},   // la casilla de cerrar de los cuadros de diálogo (todos los programas)
};
}  // namespace

// B: el botón de volver de la tabla; si no, el botón de texto «Volver», «Cancelar» o «No»; si no, el único botón de texto si dice
// «Ok» o «Aceptar» (un aviso)
const Boton *menus_volver(const std::vector<Boton> &v, bool &solo_mover) {
    solo_mover = false;
    for (auto &b : v)
        for (auto &t : VOLVER)
            if (b.img && b.img == t.h) { solo_mover = t.solo_mover; return &b; }
    const Boton *unico = nullptr;
    int textos = 0;
    for (auto &b : v) {
        if (!b.texto[0]) continue;
        if (!strcasecmp(b.texto, "Volver") || !strcasecmp(b.texto, "Cancelar") || !strcasecmp(b.texto, "No")) return &b;
        textos++;
        unico = &b;
    }
    if (textos == 1 && (!strcasecmp(unico->texto, "Ok") || !strcasecmp(unico->texto, "Aceptar"))) return unico;
    return nullptr;
}

// Las flechas de una barra de desplazamiento: botones de imagen pequeños que se repiten mientras se pulsan (comp & 8),
// por parejas en la misma columna (o fila). La pareja más cercana al punto: menos (arriba/izquierda) y más
bool menus_flechas(const std::vector<Boton> &v, int x, int y, const Boton *&menos, const Boton *&mas) {
    double mejor = 1e18;
    menos = mas = nullptr;
    auto flecha = [](const Boton &b) { return b.tipo == 2 && (b.comp & 8) && b.w <= 32 && b.h <= 32; };
    for (auto &a : v) {
        if (!flecha(a)) continue;
        for (auto &b : v) {
            if (&a == &b || !flecha(b)) continue;
            bool vertical = std::abs(a.x - b.x) <= 3 && b.y > a.y + a.h, horizontal = std::abs(a.y - b.y) <= 3 && b.x > a.x + a.w;
            if (!vertical && !horizontal) continue;
            // distancia del punto al rectángulo que abarcan las dos flechas
            int x0 = std::min(a.x, b.x), x1 = std::max(a.x + a.w, b.x + b.w), y0 = a.y, y1 = std::max(a.y + a.h, b.y + b.h);
            double dx = x < x0 ? x0 - x : x > x1 ? x - x1 : 0, dy = y < y0 ? y0 - y : y > y1 ? y - y1 : 0;
            double d = dx * dx + dy * dy;
            if (d < mejor) { mejor = d; menos = &a; mas = &b; }
        }
    }
    return menos != nullptr;
}
