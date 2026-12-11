# Overlay boundaries

The menu model and navigation state are separate from the drawing backend. Canvas depends on the
small IDrawBackend contract; the SDL implementation owns GPU resources and event translation.

```mermaid
flowchart TD
    Host --> Bridge[Overlay bridge]
    Bridge --> Controller[Overlay controller]
    Controller --> Model[Menu model and navigation]
    Controller --> Services[Settings, saves, input, audio]
    Model --> Widgets[Reusable widgets and layout]
    Widgets --> Canvas
    Canvas --> Draw[IDrawBackend]
    SDL[SDL GPU backend] -. implements .-> Draw
    Headless[Headless capture backend] -. implements .-> Draw
```

Save thumbnails are backend-owned texture handles, not SDL pointers in models. Update dirty
resources before composing draw commands; the backend performs GPU uploads. Release handles
before destroying the backend. The existing headless backend uses the same drawing contract.

Do not pass Machine, SDL events, or mutable Settings directly into reusable widgets. Keep game
actions in controller/service callbacks, input translation at the boundary, and render functions
free of gameplay effects. Further work: extract settings categories into declarative metadata;
split menu layout, navigation and rendering translation units; replace broad OverlayState access
in feature controllers with narrow services. This change does not add a virtual interface for
each widget or replace the existing game-style UI.
