# Fork workflow — spya07gg-sudo/xemu

Fork: <https://github.com/spya07gg-sudo/xemu> · Upstream:
<https://github.com/xemu-project/xemu> · Scopo: compatibilità Xbox misurata
(vedi `COMPATIBILITY.md`), build/test in `AGENTS.md`.

## Remote e branch

| Remote | URL | Uso |
| --- | --- | --- |
| `origin` | `github.com/spya07gg-sudo/xemu` | il tuo fork: push qui |
| `upstream` | `github.com/xemu-project/xemu` | solo lettura/fetch |

- `master` — copia pulita di `upstream/master`. **Mai commit diretti.**
- `xbox-compat` — integrazione della fork (docs, tracker, fix accumulati).
- `fix/<subsystem>-<slug>` — un branch per fix; si parte da `xbox-compat`
  (o da `upstream/master` se il fix è da proporre upstream, vedi sotto).

## Sync upstream

```sh
git fetch upstream
git checkout master && git merge --ff-only upstream/master
git push origin master
git checkout xbox-compat && git merge upstream/master   # o rebase dei topic
```

## Regole di lavoro

- Un fix per branch/PR, diff minimale, format commit del repo
  (`<subsystem>: <imperative summary>` + body) — dettagli in `AGENTS.md`.
- Fix hardware prima di tutto nel sottosistema (`hw/xbox/...`): niente
  workaround per singolo titolo. Se un fix è generale, valuta una PR
  upstream da un branch pulito basato su `upstream/master`.
- Ogni modifica: build + `make check-unit` + `make check-xbox`
  (+ `nxdk_pgraph_tests` per NV2A), poi scheda aggiornata in
  `COMPATIBILITY.md` con il commit verificato.
