# Xbox compatibility tracker (fork di spya07gg-sudo)

Scopo: misurare — non dichiarare — quanto questa fork di xemu fa girare bene
i titoli Xbox originali. Nessuna riga qui sotto è un risultato finché non è
stata verificata con un dump legittimo del titolo, su questa fork, al commit
indicato. Fix per singolo gioco "a tavolino" non entrano: si corregge la
causa hardware nel sottosistema, così il fix vale per molti titoli.

## Come si aggiunge una scheda

Una riga per titolo/regione, con: titolo, esito, fase del fallimento,
sottosistema sospetto, commit testato, note/log. Esiti possibili:

- `untested` — mai provato su questa fork
- `no-boot` — non arriva al menu/dash
- `menu-broken` — parte, ma menu di gioco rotto/bloccato
- `crash-in-game` — menu ok, crash o blocco in partita
- `playable` — giocabile, con difetti residui da descrivere
- `good` — giocabile senza difetti noti riscontrati

Sottosistemi (tag): `nv2a` (grafica, `hw/xbox/nv2a/`), `apu` (audio/DSP,
`hw/xbox/mcpx/apu/`), `nvnet`, `input` (XID), `xbe` (loader/kernel), `hdd`
(EEPROM/HDD), `ui` (menu xemu, `ui/xui/`), `other`.

Per stato/versione dei titoli upstream esiste già il tracking su
<https://xemu.app/#compatibility>; per segnalare un bug si usa il template
*Title Issue* del repo (`.github/ISSUE_TEMPLATE/title-issue.yml`). Questa
tabella tiene solo le verifiche fatte su questa fork, con il commit esatto.

Verifiche di regressione collegate a ogni fix hardware:
`make check-unit`, `make check-xbox`, e per la grafica la suite
`nxdk_pgraph_tests` (vedi `AGENTS.md`).

## Baseline verificata (build, non titoli)

- Fork creata da `upstream/master` `216b00c951`; toolchain locale MSYS2
  MINGW64 (gcc 16.2.0, Python 3.14.11, meson 1.9.0 via pyvenv, ninja 1.13.2).
- Build locale: `./build.sh -j8 --prefix=C:/Users/giuse/qemu-install`
  → `BUILD_EXIT:0` (1647/1647), `dist/xemu.exe` PE32+ x86-64 (~171M) + DLL;
  smoke `--version` / `-machine xbox,help` exit 0. Ricetta completa in `AGENTS.md`.
- Test locali nativi Windows: `check-xbox` 3/4 OK (`point-size`,
  `vsh_carryover`, `swizzle`); `test-nv2a-ptimer` ERROR (muore dopo
  l'header TAP, exit meson 0xC0000139, DLL identiche a `point-size` verde).
  `check-unit` si ferma al link di `test-vmstate`: `qemu_ftruncate64`
  (definita in `block/file-win32.c`, non linkata nel test) undefined.
  Sono problemi nativi MSYS2 preesistenti a questa fork (le modifiche
  della fork non toccano quei percorsi): da indagare, non da nascondere.
- CI remota Linux (run 49289990809 su `45637e90fe`): job Unit tests
  (unit + xbox) e build Linux verdi.

## Schede

| Titolo | Regione/versione | Esito | Sottosistema | Commit | Note |
| --- | --- | --- | --- | --- | --- |
| _(nessun titolo ancora verificato su questa fork)_ | | `untested` | | | Aggiungere solo dump legittimi propri |
