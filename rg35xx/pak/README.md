# PC Fútbol 4.0 for the RG35XX (MiaUI fork)

<img width="320" alt="Support N64" src="./pcf4.png" />

PC Fútbol 4.0 (the 4.1 CD, MS-DOS, 1995) through PCFSite - Source. The original DOS programs are translated to native code, with an RG35XX layer:

- **Picture:** the menus are the game's own 640x480 screen, pixel for pixel on the panel. The match (320x200) is doubled to a pixel-perfect **640x400** between black bars of 40 lines.
- **The four programs of the CD:** the main menu (`pcf4`), the Manager, the friendly match and arcade leagues  (`pcf4-pcmanag`), the Promanager (`pcf4-promanag`) and the History (`pcf4-historia`). They chain into each other as on the PC (the same process, so MinUI sees one program).
- **Sound:** the Sound Blaster, played in stereo at 44.1 kHz: the match effects and crowd (switched on in the pre-match  screen: Efectos, Ambiente). PC Fútbol 4.0 has no menu music.

## Buttons

| Button | Menus | Match |
|---|---|---|
| D-pad | jumps from button to button (the game's hand pointer moves there and the button lights up; hold to keep going). On a screen without buttons: the cursor keys | the joystick |
| A | presses the button under the pointer; elsewhere Enter (accepts a name) | the action button (hold for power, release to pass or shoot) |
| B | back: the screen's **Volver**, a window's close box, **Cancelar**/**No**, the **Ok** of a message | the joystick's second button (it also acts) |
| L / R | scroll the nearest list up / down (hold to keep scrolling); the pointer stays where it was. While the game asks for a name: the previous / next name of the list | |
| X | free-mouse mode on/off: the D-pad moves the pointer, faster the longer it is held; A clicks | |
| START | Enter | Esc (skips the line-ups) |

- **Names:** there is no on-screen keyboard. A name the game asks for comes already written from this list: MIAU,
  ROBINSON, ANDONI, ARSENIO, VALDANO, CLEMENTE, MENDOZA, CRUYFF, CAMACHO, LIENY, LENDOIRO, GIL, ROIG, LOPERA,
  DINAMIC, DAVID. JUGADOR 1 gets MIAU, JUGADOR 2 ROBINSON, and so on; **L/R** change it while the prompt is open, **A**
  accepts it. `--name=NAME` replaces MIAU. The Promanager's password prompts also start with MIAU (so a Promanager
  password is MIAU unless you change it with L/R).
- **Match control:** keep player 1 on **JOYSTICK** (the default in the pre-match screen, "Cambiar control"): the D-pad and A/B are the joystick. TECLADO would need the keyboard (F V O P, space).
- **After the first name** the game offers JUGADOR 2 (ROBINSON): press **Seguir** instead of A to play alone.

## Files

| File | What it is |
|---|---|
| `pcf4`, `pcf4-pcmanag`, `pcf4-promanag`, `pcf4-historia` | the four programs (ARM, stripped) |
| `FUTBOL4/` | the game as installed from the CD. Never written: the programs check the original files (SHA-256: a7dec137c9a1effa61730abd27d4447943aa007a2c6ddffe0b4c5b04351e4c83) |
| `saves/` | created on the first run: everything the game writes (leagues, settings, `COMFILE.DAT`), and `.borrados`, the list of install files the game has deleted |

## Launching

```sh
cd "/userdata/Ports/PC Futbol 4.pak"    # optional: the programs find FUTBOL4/ and saves/ next to themselves
./pcf4                                  # or ./pcf4 --name=David
```

**CPU.** Tested at 1.2 GHz (`overclock.elf 1296000`). A menu waiting for a button uses about 1.5% of one core (the game sleeps until the next timer tick or button); a match 13–33% (33% for a whole computer-against-computer match with the pitch scrolling all the time); memory 24–30 MB.
