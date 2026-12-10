# Contributing

Build and check with [docs/building.md](docs/building.md); `make check` must pass. The code layers
and the rules for game code are in [docs/architecture.md](docs/architecture.md).

- Title the pull request `type(scope): subject` and fill the template: What, Why, Checks. List the
  checks you ran: `make check`, a soak seed or route for a behaviour change, a screenshot for a
  visual one.
- Add one line to `CHANGELOG.md` under `[Unreleased]` for each change a player can see, under Added,
  Changed, Fixed or Removed, in the player's words. Build, test and documentation changes get no
  line. `make changelog` drafts bullets from the commits since the last tag
  ([git-cliff](https://git-cliff.org)), and CI runs `make release-check`
  ([python-kacl](https://github.com/mschmieder/python-kacl)).
- Never commit game data. The port compiles the decomp's C unmodified; a change to the game itself
  goes to the decomp.
