# Sources for the CMake link step. Cargo's crate, build.rs inputs and generated
# bindings belong to the separate archive, but its C ABI shims compile here.
{ lib, root }:
let
  fs = lib.fileset;
  engine = root + /engine;
  shared = engine + /h2shared;
  h2 = engine + /hexen2;
  hw = engine + /hexenworld;
  rust = engine + /rust;
  windows = root + /oslibs/windows;

  # Only the immediate files in these flat source directories. In particular,
  # don't walk into Cargo harnesses under rust/ or legacy hexen2/server/.
  files = dir: pattern:
    let
      matches = name: type: type == "regular" && builtins.match pattern name != null;
      names = builtins.attrNames (lib.filterAttrs matches (builtins.readDir dir));
    in fs.unions (map (name: dir + "/${name}") names);

  # Common simulation, VM and networking. Both protocols include the shared
  # BSP headers; only standalone servers use the BSP-only model loader.
  core = fs.unions [
    (engine + /CMakeLists.txt)
    (rust + /Archive.cmake)
    (fs.difference (files (root + /common) ".*\\.h|qsnprint\\.c")
      (fs.unions [ (root + /common/adivtab.h) (root + /common/anorms.h) ]))
    (files shared "(common|miniz|pr_cmds|pr_edict|pr_exec|sv_move)\\.c")
    # Every h2shared header: dedicated targets compile the same shared
    # headers as the client, and a hand-picked subset rots as headers move
    # into h2shared. Extra headers are inert unless included.
    (files shared ".*\\.h|(progs_.*|sv_effect_pool)\\.inc")
    (files rust "(net_udp_socket|phys|sv_effect|sys|world)_target\\.[ch]|sv_effect_adapter\\.inc")
  ];
  server = files shared "sv_model\\.[ch]";
  unix = files rust "sys_unix_.*\\.c";
  win = fs.unions [
    (rust + /sys_win_target.c)
    (windows + /misc/include/wsaerror.h)
  ];

  # Hexen II has a listen server. hwsv instead supplies its own host, protocol,
  # server headers and *_hw_target shims, not the Hexen II equivalents.
  hexen2 = fs.unions [
    (files h2 "(effects|host.*|net|progdefs|protocol|quake.*|server)\\.h|host\\.c|host_lifecycle\\.inc")
    (files rust ".*_h2_target\\.[ch]")
  ];
  hexenworld = fs.unions [
    (files (hw + /shared) ".*\\.h")
    (files (hw + /server) ".*\\.[ch]")
    (files rust ".*_hw_target\\.[ch]")
  ];

  # The flake's web client is WebGL2, not WEB_RENDERER=software. Keep the
  # classic d_*/r_* rasterizer and its browser adapters out of every GL build.
  client = fs.unions [
    hexen2
    (root + /common/anorms.h)
    (files h2 "(cl_.*|client|console|game_rules|gl_.*|host_vm|keys|menu.*|mod_package|particle.*|r_part.*|render.*|sbar.*|view)\\.(c|h|inc)|r_.*\\.inc")
    (files shared "(gl_.*|image|img_.*|in_sdl|md[35]mesh|mod_placeholder|partscript|pr_csqc|r_dlightvis|r_rtlights_parse|sys_sdl)\\.c")
    (fs.difference (files shared ".*\\.h|(cl_|scr_).*\\.inc|view_fields\\.inc")
      (files shared "(SDLMain|conchars_yellow|d_.*|model|r_local|r_shared|resource|rg_.*|sincos|soft_web|sv_model|web_canvas|winquake)\\.h"))
    (files rust "(render_.*|snd_.*)\\.[ch]")
    (fs.fileFilter (f: f.hasExt "glsl" || f.hasExt "inc" || f.name == "variants.txt") (engine + /shaders))
    (engine + /cmake/EmbedShaders.cmake)
  ];
  desktop = fs.unions [
    client
    (engine + /resource/hexenwail_icon.h)
    (h2 + /hw_particle_mapping.h)
    (files (hw + /shared) "(huffman|net|pmove)\\.h")
  ];
  gpu = fs.unions [
    (files shared "rg_.*\\.[ch]")
    (files (engine + /cmake) ".*Spirv\\.cmake|spirv_gen\\.c\\.in")
  ];
  source = parts: fs.toSource { inherit root; fileset = fs.unions ([ core ] ++ parts); };
in {
  linux = source [ unix desktop gpu ];
  gles = source [ unix desktop ];
  h2ded = source [ unix server hexen2 ];
  hwsv = source [ unix server hexenworld ];
  h2dedWin64 = source [ win server hexen2 ];
  win64 = source [
    win desktop gpu
    (files shared "resource\\.h|winquake\\.h|win32res\\.rc")
    (engine + /resource/hexenwail.ico)
    (engine + /cmake/CrossCompileShaders.cmake)
    (windows + /SDL3/include)
    (windows + /SDL3/lib64)
  ];
  wasm = source [
    unix
    # cl_hw.h also declares the browser's non-networked interface.
    (fs.difference client (files h2 "cl_hw\\.c|cl_hw_.*\\.(h|inc)"))
    (files (root + /libs/timidity) ".*\\.[ch]")
  ];
}
