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

Verifiche di regressione collegate a ogni fix hardware:
`make check-unit`, `make check-xbox`, e per la grafica la suite
`nxdk_pgraph_tests` (vedi `AGENTS.md`).

## Schede

| Titolo | Regione/versione | Esito | Sottosistema | Commit | Note |
| --- | --- | --- | --- | --- | --- |
| _(nessun titolo ancora verificato su questa fork)_ | | `untested` | | | Aggiungere solo dump legittimi propri |
