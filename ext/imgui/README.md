# Dear ImGui (vendored)

Dear ImGui 1.93.1 (https://github.com/ocornut/imgui, tag `v1.93.1`), MIT licence (`LICENSE.txt`): the immediate
mode GUI library the VPMU app (`src/vpmu-app`) draws its window with.

Only the files the app compiles are here, unchanged from the tag: the library (`imgui*.cpp`, `imgui*.h`, `imconfig.h`,
`imstb_*.h`) and two of its backends, `backends/imgui_impl_sdl3.*` (input and window, on SDL3) and
`backends/imgui_impl_sdlrenderer3.*` (drawing, with SDL3's renderer). Its demo, examples, docs and other backends are
left out. To update: replace these files with a newer tag's, and name the tag here.
