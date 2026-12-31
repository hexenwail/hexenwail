// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#[path = "../../src/cl_visible.rs"]
mod cl_visible;

// Include at this scope to exercise the private C-layout fields without
// exporting test accessors from the engine. No C code links into this crate.
include!("../../src/render_frame.rs");

// Consume the original backend calls in order. A trailing ':' or '=' in
// events() denotes arguments filled in by the C adapter: the integration
// check compares those byte-for-byte too. Rust-owned values are checked here.
struct Trace<'a> {
    case: i32,
    rest: &'a str,
    tick: i32,
}

impl<'a> Trace<'a> {
    #[track_caller]
    fn take(&mut self, prefix: &str) {
        self.rest = self.rest.strip_prefix(prefix).unwrap_or_else(|| {
            panic!("frame {}: expected {prefix:?} before {:?}", self.case, self.rest.get(..80).unwrap_or(self.rest))
        });
    }

    #[track_caller]
    fn field(&mut self, key: &str) -> &'a str {
        self.take(" ");
        self.take(key);
        let (value, rest) = self.rest.split_at(self.rest.find(' ').unwrap_or(self.rest.len()));
        self.rest = rest;
        value
    }

    #[track_caller]
    fn events(&mut self, calls: &str) {
        for call in calls.split_ascii_whitespace() {
            if call.ends_with([':', '=']) {
                self.field(call);
            } else {
                self.take(" ");
                self.take(call);
            }
        }
    }

    fn clock(&mut self) {
        self.tick += 1;
        // Software setup can print a surface count immediately after clockN.
        self.take(" clock");
        let n = self.rest.bytes().take_while(u8::is_ascii_digit).count();
        let (number, rest) = self.rest.split_at(n);
        assert_eq!(number.parse::<i32>().unwrap(), self.tick);
        self.rest = rest;
    }
}

fn replay(text: &str, count: usize, run: impl Fn(&mut Trace)) {
    assert_eq!(text.lines().count(), count);
    for (i, line) in text.lines().enumerate() {
        let (id, rest) = line.split_once(':').unwrap();
        assert_eq!(id.parse::<usize>().unwrap(), i);
        let mut trace = Trace { case: i as i32, rest, tick: 0 };
        run(&mut trace);
        assert_eq!(trace.rest, "", "unconsumed events in frame {i}");
    }
}

fn projection(t: &mut Trace, mirror: bool, water: bool, refract: bool) {
    let i = t.case;
    let full = i % 5 == 0;
    let mut p = Projection {
        x: if full { 0 } else { 12 }, y: if full { 0 } else { 9 },
        width: if full { 800 } else { 280 }, height: if i % 5 <= 1 { 600 } else { 154 },
        far_clip: [8192., 80., 1e6][(i % 3) as usize], deform: (i % 3) as f32,
    };
    unsafe { R_FrameProjection(&mut p, 800, 600, 640, 480, (i % 5 != 3) as i32, (mirror || i % 2 == 0) as i32) };
    let scale = if water { 2 } else { 1 };
    t.events("threshold:0.01");
    assert_eq!(t.field("vp:"), format!("{},{},{},{}", 2+p.x, 4+p.y, p.width/scale, p.height/scale));
    if p.deform != 0.0 {
        assert_eq!(t.field("deform:"), format!("0,{},75,4,4,3.06931", p.deform));
    }
    t.events("GL_MatrixMode=1 GL_LoadIdentity");
    assert_eq!(t.field("proj:").rsplit(',').next().unwrap().parse::<f32>().unwrap(), p.far_clip);
    if water { t.events("R_WaterReflect_RefractPass="); }
    t.events(match R_ProjectionFlip(mirror as i32, (i % 7 != 5) as i32, water as i32, refract as i32) {
        0 => "R_SetCullFace=4",
        1 => "flip:-1,1,1 R_SetCullFace=3",
        2 => "flip:1,-1,1 R_SetCullFace=3",
        _ => unreachable!(),
    });
    t.events("GL_MatrixMode=2 GL_LoadIdentity rot: rot: rot: rot: rot: tr: getmodel: R_SetCull= R_SetBlend=0 R_SetDepthTest=1");
}

const GRID: &str = "grid: R_LightCluster_BindForWorld R_LightCluster_BindForAlias";

fn scene(t: &mut Trace, pass: GLFrame, visible: &mut i32) {
    use GLScene::*;
    let i = t.case;
    let mirror = pass == GLFrame::MirrorScene;
    let refract = pass == GLFrame::RefractScene;
    let water = refract || pass == GLFrame::ReflectScene;
    let clients = if i % 4 == 1 { 4 } else { 1 };
    let mut op = Start;
    loop {
        op = R_GLSceneNext(op, clients, mirror as i32, water as i32);
        if i % 3 == 2 && matches!(op, ShadowPrepare | MarkLeaves | World | Sky | Entities | Dlights) { t.clock(); }
        match op {
            Start => unreachable!(),
            Clamp => t.events("clamp:0"),
            Animate => t.events("light:"),
            Camera => t.events("camera:"),
            Leaf => t.events("leaf:"),
            Tint => t.events("color:"),
            Blend => t.events("blend:"),
            WorldFrame => t.events("world:"),
            Frustum => t.events("frustum:"),
            SetupGL => projection(t, mirror, water, refract),
            Grid => t.events(GRID),
            Oblique => t.events("R_WaterReflect_Oblique"),
            ShadowPrepare => t.events("R_Shadow_Prepare"),
            ShadowDraw => t.events("R_ProfileShadowTimestamp=0 R_Shadow_Draw R_ProfileShadowTimestamp=1"),
            Styles => t.events("R_LightStyles_FrameSetup"),
            Fog => t.events("fog:"),
            MarkLeaves => t.events("mark:"),
            EnableFog => t.events("Fog_EnableGFog"),
            World => {
                let count = t.field("draw:").split(',').nth(3).unwrap().parse::<i32>().unwrap();
                assert_eq!(count, *visible, "frame {i}");
            }
            Decals => t.events("R_DrawDecals"),
            Capture => t.events("R_SSAO_CaptureWorld"),
            Sky => t.events("Sky_DrawSky"),
            Sound => t.events("S_ExtraUpdate"),
            Entities => { t.events("ents:"); *visible += 1; }
            SSAO => t.events("R_SSAO_Apply"),
            DisableFog => t.events("Fog_DisableGFog"),
            Dlights => t.events("R_RenderDlights"),
            Done => return,
        }
        if i % 3 == 2 && matches!(op, ShadowPrepare | MarkLeaves | Decals | Sky | Entities | Dlights) { t.clock(); }
    }
}

fn gl_view(t: &mut Trace, gpu_backend: bool) {
    use GLFrame::*;
    let i = t.case;
    let scenario = i % 7;
    let mut visible = if i % 13 == 1 { 8 } else { 2 };
    let mut entities = [core::ptr::null_mut(); 8];
    let mut viewer = 0u8;
    let mut saved = 0;
    let mut repeats = i % 2;
    let mut v = View {
        no_refresh: (i == 0) as i32, world: (i != 1 && i != 2) as i32,
        speeds: i % 3, whole_frame: i % 2, finish: (i % 4 != 0) as i32,
        stencil: i % 3, reversed: i % 2, clear_color: i % 2, mirror: 0, result: 0,
        entities: 0, refracting: 0, empty: i % 2, trans_water: 0,
        alpha: [-2., 0.35, 3.][(i % 3) as usize],
        mirror_alpha: if scenario >= 5 || i % 2 != 0 { 0.7 } else { 1. },
        depth_min: 0., depth_max: 0.,
    };
    let mut op = Start;
    loop {
        op = unsafe { R_GLFrameNext(op, &mut v) };
        match op {
            Start => unreachable!(),
            Warmup => t.events("GL_WarmupShaders=1"),
            Relink => t.events("CL_VisEdictsForRender"),
            WaterAlpha => assert_eq!(t.field("alpha:"), format!("{},-1", v.alpha)),
            NullWorld => t.events("ERROR:R_RenderView: NULL worldmodel"),
            TimeLast | SaveCounters | ResetCounters | ReflectMirror | RestoreMirror | RestoreTint => (),
            TimeNow | ProfileWorldEnd => t.clock(),
            ProfileBegin => t.events("R_ProfileInit R_ProfileReport R_ProfileBeginFrame"),
            Finish => {
                if gpu_backend { t.events("R_GPU="); }
                t.events(if gpu_backend && i % 3 == 1 { "RG_Finish" } else { "glFinish" });
            }
            ClearColor | Clear => {
                t.events(if op == ClearColor { "R_ClearBuffers=3" } else { "R_ClearBuffers=2" });
                t.events("R_SetDepthFunc=");
                assert_eq!(t.field("depth:"), format!("{},{}", v.depth_min, v.depth_max));
            }
            ClearStencil => t.events("R_SetClearStencil=0 R_ClearBuffers=4"),
            ProfileWorld => { t.events("R_ProfileTimestamp=3"); t.clock(); }
            Scene | ReflectScene | RefractScene | MirrorScene => {
                scene(t, op, &mut visible);
                if op == Scene { v.mirror = (scenario >= 5) as i32; }
            }
            WaterFrame => t.events("R_WaterReflect_BeginFrame"),
            ChooseWater => {
                t.events("choose:");
                v.result = (scenario != 0) as i32;
                v.entities = (scenario == 3) as i32;
            }
            Stash => t.events("getvp: R_WaterReflect_Stash"),
            BeginWater => { t.events("target"); v.result = (scenario != 1) as i32; }
            ReflectWater => { t.events("getproj:"); saved = visible; }
            AddWaterViewer | AddMirrorViewer => {
                unsafe {
                    R_ReflectViewer((i % 9 == 2) as i32, (i % 8 != 2) as i32, (i % 8 == 5) as i32,
                                    &mut viewer, entities.as_mut_ptr(), &mut visible, 8);
                }
            }
            WaterNoDepth | NoDepth | MirrorNoDepth => t.events("R_SetDepthMask=0"),
            WaterTrans | MirrorFirst => assert!(t.field("trans:").starts_with("1,")),
            WaterAll | MirrorAll => assert!(t.field("water:").starts_with("0,")),
            WaterTransEnd | MirrorLast => assert!(t.field("trans:").starts_with("0,")),
            WantRefract => { t.events("R_WaterReflect_WantRefraction="); v.result = (scenario == 4) as i32; }
            Refract => { visible = saved; t.events("refract"); }
            EndWater => t.events("end-target"),
            RestoreWater => {
                visible = saved;
                t.events("vp: GL_MatrixMode=1 matrix: GL_MatrixMode=2 matrix: R_SetCullFace=4 R_SetDepthMask=1");
            }
            RestoreFrustum | MirrorFrustum => t.events("frustum:"),
            RestoreWorld | MirrorWorld => t.events("world:"),
            RestoreGrid | MirrorGrid => t.events(GRID),
            RestoreFog | MirrorFog => t.events("fog:"),
            Unstash => t.events("R_WaterReflect_Unstash"),
            ProfileParticles => t.events("R_ProfileTimestamp=4"),
            Opaque => assert!(t.field("water:").starts_with("1,")),
            Capture => t.events("R_Coronas_WantDepth= GL_SoftDepth_Capture="),
            ProfileWater => t.events("R_ProfileTimestamp=5"),
            BeginOit => t.events("OIT_BeginTranslucency"),
            Particles | MirrorParticles => t.events("R_DrawParticles"),
            TransFirst | TransLast => assert_eq!(t.field("trans:").split(',').next().unwrap().parse::<i32>().unwrap(), v.trans_water),
            WaterTranslucent => assert!(t.field("water:").starts_with("2,")),
            ProfileTrans => t.events("R_ProfileTimestamp=6"),
            NextPass => { t.events("next:"); v.result = repeats; repeats = 0; }
            EndOit => t.events("GL_GetSceneFBO=7 OIT_EndTranslucency=7"),
            Glows => t.events("R_DrawAllGlows"),
            Coronas => t.events("R_DrawCoronas"),
            ProfileVm => t.events("R_ProfileTimestamp=7"),
            ViewModel => t.events("R_DrawViewModel"),
            ProfileMirror => t.events("R_ProfileTimestamp=8"),
            Boxes => t.events("R_ShowBoundingBoxes"),
            Lights => t.events("R_RTLights_DrawDebug"),
            Skeletons => t.events("R_ShowSkeletons"),
            Tris => t.events("R_ShowTris"),
            Points => t.events("R_ShowPointFile"),
            MirrorDepth | ViewDepth => {
                assert_eq!(t.field("depth:"), format!("{},{}", v.depth_min, v.depth_max));
                t.events("R_SetDepthFunc=");
            }
            MirrorCapture => t.events("GL_SoftDepth_Capture=0"),
            RestoreMatrices => t.events("R_SetBlend=1 GL_MatrixMode=1 flip: R_SetCullFace=4 GL_MatrixMode=2 matrix:"),
            MirrorTexture => t.events("blendfn: rgba: opaque: glass: glass: rgba: R_SetBlend=0"),
            ProfileEnd => t.events("R_ProfileTimestamp=9 R_ProfileEndFrame"),
            ShadowDebug => t.events("R_Shadow_DrawDebug"),
            Blend => t.events("final:"),
            Times => t.events("R_PrintTimes"),
            Done => break,
        }
    }
    t.events("profile:");
    assert_eq!(t.field("vis:").parse::<i32>().unwrap(), visible);
    t.events("time:");
}

#[test]
fn gl_views() {
    replay(include_str!("gl-view.txt"), 84, |t| gl_view(t, true));
    replay(include_str!("gles-view.txt"), 84, |t| gl_view(t, false));
}

fn soft_setup(t: &mut Trace) -> i32 {
    use SoftSetup::*;
    let i = t.case;
    let mut s = crate::Setup {
        clients: if i % 4 == 1 { 4 } else { 1 }, surfaces: (i % 11 == 1) as i32,
        edges: (i % 13 == 1) as i32, ambient: if i % 3 == 0 { -10 } else { 37 },
        local: i % 5, water_warp: i % 5, underwater: (i % 2 == 0) as i32,
        warp: (i % 3 == 0) as i32, changed: i % 2,
        width: if i % 4 == 1 { 160 } else { 811 }, height: if i % 3 == 0 { 241 } else { 650 },
        max_width: 320, max_height: 300, lines: 24, aspect: 1.25,
    };
    let mut op = Start;
    loop {
        op = unsafe { R_SoftSetupNext(op, &mut s) };
        match op {
            Start => unreachable!(),
            Cheats => s.ambient = 0,
            Surfaces => t.take("Used 13 of 49 surfs; 13 max\\n"),
            Edges => t.take("Used 15 of 123 edges; 15 max\\n"),
            Ambient | Remote | Warp | SaveBase | Reset => (),
            Check => t.events("R_CheckVariables"),
            Animate => t.events("light:"),
            Camera => t.events("camera:"),
            Leaf => t.events("leaf:"),
            Resize | RestoreView => {
                if op == Resize { assert_eq!(t.field("vrect:"), format!("{},{},{}", s.width, s.height, s.lines)); }
                assert_eq!(hex_float(t.field("changed:").split(',').next().unwrap()), s.aspect as f64);
            }
            Transform => t.events("R_TransformFrustum"),
            Sky => t.events("R_SetSkyFrame"),
            Indexes => t.events("R_SetUpFrustumIndexes"),
            Setup => {
                let mut fields = t.field("setup:").split(',');
                assert_eq!(fields.next().unwrap().parse::<i32>().unwrap(), s.ambient);
                assert_eq!(fields.nth(3).unwrap().parse::<i32>().unwrap(), s.warp);
            }
            Done => return s.warp,
        }
    }
}

#[test]
fn software_views() {
    use SoftFrame::*;
    replay(include_str!("software-view.txt"), 84, |t| {
        let i = t.case;
        let mut f = Software {
            hunk: if i == 3 { 1 } else { 8 }, globals: 0, world: (i != 1 && i != 2) as i32,
            speeds: i % 3, dspeeds: (i % 3 == 2) as i32, graph: (i % 4 == 2) as i32,
            whole_frame: i % 2, pick: i % 2, translucent: i % 4, allow: 0, warp: 0,
            stats: (i % 7 == 3) as i32, report_surfaces: i % 2, surfaces: 0,
            report_edges: i % 5, edges: 0,
        };
        t.events("Hunk_LowMark=");
        let mut op = Start;
        loop {
            op = unsafe { R_SoftFrameNext(op, &f) };
            match op {
                Start | GlobalsError => unreachable!(),
                HunkError => t.events("ERROR:Hunk is missaligned"),
                Relink => t.events("CL_VisEdictsForRender"),
                TimeLast => (),
                TimeNow | TimeEntities | TimeViewModel | EndParticles => t.clock(),
                Setup => f.warp = soft_setup(t),
                Pick => t.events("pick:"),
                Mark => t.events("mark:"),
                LowPrecision => t.events("Sys_LowFPPrecision"),
                NullWorld => t.events("ERROR:R_RenderView_: NULL worldmodel"),
                SoundBefore | SoundAfter => t.events("VID_UnlockBuffer S_ExtraUpdate VID_LockBuffer"),
                Opaque => {
                    t.events("edges:0");
                    f.allow = i % 3;
                    if i % 6 == 5 { f.edges = 5; f.surfaces = 2; }
                }
                Entities => t.events("R_DrawEntitiesOnList"),
                Translucent => t.events("edges:1"),
                ViewModel => t.events("R_DrawViewModel"),
                TimeParticles => { t.clock(); t.clock(); }
                Particles => t.events("R_DrawParticles"),
                Warp => t.events("D_WarpScreen"),
                Color => t.events("color:"),
                Graph => t.events("R_TimeGraph"),
                AliasStats => t.events("R_PrintAliasStats"),
                Times => t.events("R_PrintTimes"),
                DSpeeds => t.events("R_PrintDSpeeds"),
                SurfOut => t.take("Short 2 surfaces\\n"),
                EdgeOut => t.take("Short roughly 3 edges\\n"),
                HighPrecision => t.events("Sys_HighFPPrecision"),
                Done => break,
            }
        }
        t.events("timings: time:");
    });
}

// The C recorder prints binary values with %a. Its clocks and aspects are
// nonnegative, finite, normal (or zero) and exactly representable in f64.
fn hex_float(value: &str) -> f64 {
    let (hex, power) = value.strip_prefix("0x").unwrap().split_once('p').unwrap();
    let (whole, frac) = hex.split_once('.').unwrap_or((hex, ""));
    let mantissa = u64::from_str_radix(&format!("{whole}{frac}"), 16).unwrap();
    mantissa as f64 * 2f64.powi(power.parse::<i32>().unwrap() - 4 * frac.len() as i32)
}

fn screen(t: &mut Trace, gl: bool, gles: bool) {
    use Screen::*;
    let i = t.case;
    let mut disabled = (i % 6 == 3 || i == 4 || i == 180) as i32;
    let start = if i % 5 == 0 && i != 180 { -0.374 } else { -0.375 };
    let mut next = if i % 7 == 4 { 0.126 } else { 0.125 };
    let mut frames = if i == 180 { 2 } else { i / 4 % 3 };
    let step = if i / 3 % 5 == 0 { 0.001 } else if i % 7 == 2 { 0.025 } else { 0.125 };
    let (mut draw_start, mut drawn, mut cost) = (0., 0., 0.025);
    let original = (i % 13 == 9) as i32;
    let mut s = Display {
        gl: gl as i32, gles: gles as i32, fullscreen: 1, blocked: (i == 1) as i32,
        skip: (i == 2) as i32, result: 0, active: (i % 4 != 1) as i32,
        dedicated: (i == 5) as i32, initialized: (i != 3) as i32, console: (i != 4) as i32,
        live: 0, startup: (i % 3 == 0) as i32, recalc: (i % 3 == 1) as i32,
        need_full: (i % 3 == 1) as i32, plaque: (i % 2 == 0) as i32, full: i % 6, top: i % 4,
        pages: 2, intermission: (i % 5 == 2) as i32, dialog: (i % 17 == 7) as i32,
        loading: original, world: (i % 7 != 5) as i32, signed_on: (i % 8 != 7) as i32,
        crosshair: i % 3, demo: (i % 4 == 2) as i32, fps: (i % 4 == 0) as i32,
        clock: if i % 6 == 2 { 3 } else { 0 }, speed: (i % 8 == 1) as i32, fields: 1,
        shot: (gles && i % 3 == 1) as i32, copy_all: 7, copy_top: 7,
    };
    let mut op = Start;
    loop {
        op = unsafe { SCR_FrameNext(op, &mut s) };
        match op {
            Start => unreachable!(),
            Minimized => { t.events("VID_IsMinimized="); s.result = (i == 6) as i32; }
            Reset => {
                s.copy_top = 0;
                s.copy_all = 0;
                let real = if i % 7 < 2 { 25.01 } else { 25. };
                if SCR_FrameTimeout(disabled, (i % 5 == 3) as i32, real, 0.) != 0 {
                    t.take(" end log:load timeout.\\n");
                    disabled = 0;
                    s.loading = 0;
                    s.active = 0;
                }
                s.result = disabled;
            }
            Due => { t.clock(); s.result = unsafe { SCR_FrameDue(s.active, 0.125, start, next, &mut draw_start) }; }
            EndBatch => t.events("SCR_LoadBatchEnd"),
            Ready | Pages | Overlay | Info => (),
            Live => s.loading |= s.live,
            BeginTime | PresentTime => t.clock(),
            Begin => assert_eq!(t.field("begin:").parse::<i32>().unwrap(), s.live),
            BeginPost => t.events("GL_PostProcess_BeginFrame"),
            Zoom => t.events("zoom"),
            Refdef => t.events("SCR_CalcRefdef"),
            BackBuffer | MapOverlay | LiveMap => t.events("D_EnableBackBufferAccess"),
            CheckCenter => { t.events("SCR_CheckDrawCenterString2="); s.result = (i % 5 != 0) as i32; }
            ClearAll | ClearTop => {
                t.events(if op == ClearAll { "clear:0,0,800,600" } else { "clear:0,0,800,100" });
                t.events("Sbar_Changed");
                s.copy_all = 1;
            }
            SetupConsole => t.events("SCR_SetUpToDrawConsole"),
            Unmap | UnmapOverlay => t.events("D_DisableBackBufferAccess"),
            ResetPick => s.fields = 0,
            Quake => { t.events("SbarQ_Screens="); s.result = i % 2; }
            Lock => t.events("VID_LockBuffer"),
            View => { t.events("view"); s.fields = (i % 4 == 3) as i32; }
            Unlock => t.events("VID_UnlockBuffer"),
            End3D => {
                t.events("GL_PostProcess_End3D");
                if !gles { t.events("GL_PostProcess_Active="); s.result = i % 2; }
            }
            HiZ => t.events("R_BuildHiZForNextFrame"),
            Set2D => t.events("GL_Set2D"),
            TileClear => t.events("SCR_TileClear"),
            DialogBar | Status => t.events("Sbar_Draw="),
            DialogCanvas | Default => t.events("GL_SetCanvas=5"),
            DialogFade | Fade => t.events("Draw_FadeScreen"),
            Notify => { t.events("SCR_DrawNotifyString"); s.copy_all = 1; }
            Intermission => t.events("SCR_DrawIntermission"),
            Backdrop => t.events("Draw_MenuBackdrop"),
            Loading => assert_eq!(t.field("loading:"), format!("{},{}", s.live, s.loading)),
            Blood => t.events("R_TextEff_DrawBlood"),
            Crosshair => t.events("Draw_Crosshair"),
            Ram => t.events("SCR_DrawRam"),
            Net => t.events("SCR_DrawNet"),
            Turtle => t.events("SCR_DrawTurtle"),
            Pause => t.events("SCR_DrawPause"),
            PointLabel => t.events("SCR_DrawPointFileLabel"),
            Center | SoftCenter => t.events("SCR_CheckDrawCenterString"),
            Hud => { t.events("CSQC_DrawHud="); s.result = (i % 3 == 0) as i32; }
            Demo => t.events("SCR_DrawDemoBar"),
            Canvas => t.events(if gl { "GL_SetCanvas=6" } else { "GL_SetCanvas=5" }),
            Readouts => t.events("corner: info:"),
            Fields => t.events("fields:"),
            Stats => t.events("SCR_DrawDevStats"),
            Plaque => t.events("plaque:"),
            Console => t.events("SCR_DrawConsole"),
            Menu => t.events("M_Draw"),
            Objectives => t.events("SCR_DrawObjectives"),
            Palette => { t.events("palette"); s.copy_top |= (i % 3 == 1) as i32; s.copy_all |= (i % 3 == 2) as i32; }
            EndPost => t.events("GL_PostProcess_EndFrame"),
            Screenshot => t.events("shot:png80,0"),
            Present => t.events("GL_EndRendering"),
            Startup => { t.events("startup:"); if i % 2 != 0 { s.startup = 0; } }
            Warmup => t.events("GL_WarmupShaders=0"),
            FrameDone => {
                t.clock();
                let now = 0.125 + (t.tick - 1) as f64 * step;
                unsafe { SCR_FrameCompleted(now, draw_start, &mut drawn, &mut cost, &mut frames, &mut next) };
            }
            Restore => s.loading = original,
            LiveLoading => t.events("loading:1,1"),
            LiveUnmap => { t.events("D_DisableBackBufferAccess"); s.loading = 0; }
            LiveUpdate | UpdateAll => t.events("present:0,0,800,600,0"),
            UpdateTop => t.events("present:0,0,800,576,0"),
            UpdateView => t.events("present:12,9,280,154,0"),
            Done => break,
        }
    }
    assert_eq!(t.field("state:"), format!("{},{},{},0,{}", s.copy_all, s.copy_top, s.loading, s.fields));
    let mut load = t.field("load:").split(',');
    assert_eq!(load.next().unwrap().parse::<i32>().unwrap(), disabled);
    assert_eq!(load.next().unwrap().parse::<i32>().unwrap(), frames);
    for value in [draw_start, drawn, cost, next] {
        assert_eq!(hex_float(load.next().unwrap()), value, "screen {i}");
    }
    assert!(load.next().is_none());
    if !gl { assert_eq!(t.field("pages:"), format!("{},{}", s.full, s.top)); }
}

#[test]
fn screens() {
    replay(include_str!("gl-screen.txt"), 181, |t| screen(t, true, false));
    replay(include_str!("gles-screen.txt"), 181, |t| screen(t, true, true));
    replay(include_str!("software-screen.txt"), 181, |t| screen(t, false, false));
}

#[test]
fn loading_budget() {
    for since in [0., 1234.] {
        for in_tick in [0, 1] {
            for disabled in [0, 1] {
                for seconds in [24.999, 25., 25.001] {
                    assert_eq!(SCR_FrameTimeout(disabled, in_tick, since + seconds, since),
                               (disabled == 1 && in_tick == 0 && seconds > 25.) as i32);
                }
            }
        }
    }
    let (mut drawn, mut cost, mut frames, mut next) = (0., 0., 0, 0.);
    let mut total = 0.;
    for elapsed in [0.001, 0.015, 0.25, 0.02, 0.01, 0.0] {
        let start = next + 0.5;
        let mut stamp = -1.;
        for (active, now) in [(0, start), (1, start - 0.001)] {
            assert_eq!(unsafe { SCR_FrameDue(active, now, start - 0.5, next, &mut stamp) }, 0);
            assert_eq!(stamp, -1.);
        }
        assert_eq!(unsafe { SCR_FrameDue(1, start, start - 0.5, next, &mut stamp) }, 1);
        assert_eq!(stamp, start);
        let previous = cost;
        unsafe { SCR_FrameCompleted(start + elapsed, stamp, &mut drawn, &mut cost, &mut frames, &mut next) };
        total += elapsed;
        assert!((total - drawn).abs() < 1e-12);
        let average = if frames == 1 { elapsed } else { (previous + elapsed) / 2. };
        assert!((cost - average).abs() < 1e-12);
        assert!((next - start - (20. * average).clamp(0.1, 2.)).abs() < 1e-12);
    }
    assert_eq!(frames, 6);
}

#[test]
fn projection_and_viewer() {
    for bits in 0..16 {
        let (mirror, horizontal, water, refract) = (bits & 1, bits & 2, bits & 4, bits & 8);
        let flip = R_ProjectionFlip(mirror, horizontal, water, refract);
        assert_eq!(flip == 1, mirror != 0 && horizontal == 0);
        assert_eq!(flip == 2, (mirror != 0 && horizontal != 0) || (mirror == 0 && water != 0 && refract == 0));
        for count in 0..=9 {
            let mut viewer = 0u8;
            let mut list = [core::ptr::null_mut(); 8];
            let mut used = count;
            unsafe { R_ReflectViewer(mirror, horizontal, water, &mut viewer, list.as_mut_ptr(), &mut used, 8) };
            let eligible = bits & 7 == 2 && count < 8;
            assert_eq!(used, count + eligible as i32);
            let mut expected = [core::ptr::null_mut(); 8];
            if eligible { expected[count as usize] = &mut viewer; }
            assert_eq!(list, expected);
        }
    }
    for target in [319, 640, 1023] {
        for left in 0..=50 {
            let mut p = Projection { x: left, y: 0, width: 800 - left, height: 600, far_clip: 8192., deform: 1. };
            unsafe { R_FrameProjection(&mut p, 800, 600, target, 600, 1, 1) };
            assert_eq!(p.x, (left * target / 800 - 1).max(0));
            assert_eq!((p.x + p.width, p.y, p.height), (target, 0, 600));
        }
    }
}

#[test]
fn scene_passes() {
    use GLScene::*;
    for clients in [1, 2, 16] {
        for reflected in [0, 1] {
            for water in [0, 1] {
                let mut op = Start;
                let mut seen = [false; Done as usize];
                loop {
                    op = R_GLSceneNext(op, clients, reflected, water);
                    if op == Done { break; }
                    assert!(!std::mem::replace(&mut seen[op as usize], true));
                }
                let has = |op: GLScene| seen[op as usize];
                assert_eq!(has(Clamp), clients > 1);
                assert_eq!(has(Oblique), water != 0);
                for stage in [Leaf, Tint, Blend, Capture, SSAO] { assert_eq!(has(stage), water == 0); }
                for stage in [ShadowPrepare, ShadowDraw] { assert_eq!(has(stage), water == 0 && reflected == 0); }
                for stage in [World, Grid, Entities, Fog, DisableFog, Dlights] { assert!(has(stage)); }
            }
        }
    }
}

#[test]
fn software_pages() {
    use Screen::*;
    for pages in 1..=4 {
        for full in 0..=6 {
            for top in 0..=6 {
                // All Display fields are plain integer flags or counters.
                let mut s: Display = unsafe { std::mem::zeroed() };
                s.pages = pages;
                s.full = full;
                s.top = top;
                let op = unsafe { SCR_FrameNext(BackBuffer, &mut s) };
                assert!(op == Pages);
                assert_eq!((s.full, s.top), (full + 1, top + (full >= pages) as i32));
                let expected = if full < pages { ClearAll } else if top < pages { ClearTop } else { SetupConsole };
                assert!(unsafe { SCR_FrameNext(op, &mut s) } == expected);
            }
        }
    }
}
