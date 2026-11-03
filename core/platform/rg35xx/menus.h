// PCF7 — RG35XX: los botones de las ventanas de PC Fútbol 4.0 vistos desde el anfitrión (menus.cpp)
#pragma once
#include "rt.h"

#include <string>
#include <vector>

struct Boton {
    u32 dir;              // el botón en MEM
    int x, y, w, h;       // en la pantalla del juego
    u32 tipo, comp, estado, id;
    u32 img;              // huella de la imagen (botones de imagen), 0 si no tiene
    char texto[24];       // el rótulo (botones de texto, tipo 1), "" si no tiene
};

std::vector<Boton> menus_botones(bool cima);   // los de las ventanas que el juego atiende (cima: o la de arriba; vacío: no hay)
const Boton *menus_bajo(const std::vector<Boton> &v, int x, int y);
const Boton *menus_siguiente(const std::vector<Boton> &v, int x, int y, int dir);   // 0 arriba 1 abajo 2 izq 3 der
const Boton *menus_volver(const std::vector<Boton> &v, bool &solo_mover);   // el botón de volver de la pantalla
bool menus_flechas(const std::vector<Boton> &v, int x, int y, const Boton *&menos, const Boton *&mas);   // barra de desplazamiento
// un texto del juego abierto (el editor): el nombre actual y el anterior/siguiente de la lista (paso -1/+1)
bool menus_texto(int paso, std::string &actual, std::string &nuevo);
bool menus_lista();   // un menú de nombres del partido abierto (solo lee los cursores e Intro)
