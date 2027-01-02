#!/usr/bin/env bash
# check-rust-archives.sh -- #233: one target-specific Rust staticlib per binary.
# Requires a native three-target build (shared by check-rust.sh). Run in nix develop.
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
for tool in cmake nm; do
    command -v "$tool" >/dev/null || { echo "FAIL: $tool missing" >&2; exit 2; }
done
build=$(rust_gate_engine_build "$work")
common=engine_storage,byteorder,bspx,sys_files,host_string,hashindex,mathlib,sizebuf,crc,link_ops,msg_io,strlcpy,strlcat,cvar,zone,cmd,quakefs,world_trace,world_hull,world_link,world_move,sv_move,sv_phys,sv_phys_push,sv_phys_walk,sv_phys_move

check_count() { # file symbol expected-count
    local count
    count=$(nm -g --defined-only "$1" | grep -cE " [A-Z] $2\$" || true)
    if [ "$count" -ne "$3" ]; then
        echo "FAIL: $1 has $count definitions of $2; expected $3" >&2
        exit 1
    fi
}

for target in hexenwail h2ded hwsv; do
    case "$target" in
        hexenwail) variant=client; features=$common,wad,net_loop_h2,cl_string,texteff,game_rules,draw_charset,cl_inlude,cl_parse_h2,cl_entities,cl_demo,cl_input,cl_content,chase,cdaudio,render_frame,render_vis,lightmap_policy,render_state,platform_input,platform_web,mod_placeholder,platform_window,reflection,gl_matrix,rtlights_parse,md3mesh,md5mesh,platform_loader,platform_vulkan,snd_mix,playback_client,platform_audio,audio_runtime,mixer,mp3,flac,vorbis,opus,umx,xmp,fluidsynth,platform_alsa,sys_unix,net_bsd_h2,net_udp_h2,huffman,net_udp_hw,net_chan,cl_hw_serverdata,cl_entities_hw,cl_predict_hw,debuglog,cfgfile,localization,sv_main_sound,sv_main_ents,sv_main_datagram,sv_main_connect,sv_main_inv,sv_main_spawn,sv_main_init,net_lifecycle_h2,sv_user_h2,sv_input_h2,host_tick,sv_effect_h2,host_save,sv_quakestats;
            wad=1; info=0; hw=1 ;;
        h2ded) variant=h2ded; features=$common,sys_unix_server,net_bsd_h2,net_udp_h2,h2ded_target,debuglog,cfgfile,localization,sv_main_sound,sv_main_ents,sv_main_datagram,sv_main_connect,sv_main_inv,sv_main_spawn,sv_main_init,net_lifecycle_h2,sv_user_h2,sv_input_h2,host_tick,sv_effect_h2,host_save,sv_quakestats;
            wad=0; info=0; hw=0 ;;
        hwsv) variant=hwsv; features=$common,info_str,huffman,net_udp_hw,net_chan,pmove,world_trace_hw,sys_unix_hw,sv_ents_hw,sv_main_hw,sv_user_hw,sv_multicast_hw,sv_send_hw,sv_spawn_hw,sv_effect_hw,sv_ucmd_hw,sv_ccmds_hw,sv_redirect_hw;
            wad=0; info=1; hw=1 ;;
    esac
    archive="$build/rust/$variant/libengine_rs.a"
    manifest="$build/rust/archive-$target.txt"
    links="$build/rust/link-libraries-$target.txt"
    binary="$build/bin/$target"
    if [ "$variant" = client ]; then
        features=${features/$common,/$common,vm_callbacks,}
    fi
    features=pr_exec_live,$features
    expected="$target|$archive|$features"
    [ "$(cat "$manifest")" = "$expected" ] || {
        echo "FAIL: archive/feature mapping in $manifest differs from $expected" >&2
        exit 1
    }
    [ -f "$archive" ] && [ -x "$binary" ] || {
        echo "FAIL: missing archive or binary for $target" >&2; exit 1;
    }
    # The generated LINK_LIBRARIES property works for both Make and Ninja.
    # Check the concrete Make link command too, when available.
    [ -f "$links" ] || { echo "FAIL: missing link manifest $links" >&2; exit 1; }
    for link in "$links" "$build/CMakeFiles/$target.dir/link.txt"; do
        [ -f "$link" ] || continue
        found=$(grep -oE 'rust/(client|h2ded|hwsv)/(libengine_rs\.a|engine_rs\.lib)' "$link" || true)
        [ "$found" = "rust/$variant/libengine_rs.a" ] || {
            echo "FAIL: $target links '$found', expected exactly rust/$variant/libengine_rs.a ($link)" >&2
            exit 1
        }
        if grep -Eq '(-z,muldefs|--allow-multiple-definition)' "$link"; then
            echo "FAIL: $target uses duplicate-definition linker workaround" >&2
            exit 1
        fi
    done
    # Link and archive must agree on ownership: target-only ports are absent,
    # not merely unused, in the other two variants. Each binary has exactly
    # one Rust panic/personality definition from its one linked archive.
    for file in "$archive" "$binary"; do
        check_count "$file" rust_eh_personality 1
        check_count "$file" VM_PollNative 1
        check_count "$file" HWCL_AllocExplosionSlot 0
        check_count "$file" HWCL_AllocExplosion 0
        check_count "$file" HWCL_TryBeam 0
        check_count "$file" HWCL_TryPrecacheTEntSounds 0
        check_count "$file" CL_CreateStream 0
        for sym in BSPX_Setup BSPX_FindLump BSPX_LightmapLumps BSPX_FaceLightmap; do
            check_count "$file" "$sym" 1
        done
        for sym in VM_DecodeStatements VM_ValidateBytecode VM_TransferImage VM_StringAt \
                   VM_NextSave VM_Frame VM_Normalize VM_CheckClient VM_WriteByte VM_EffectSlot; do
            check_count "$file" "$sym" 1
        done
        check_count "$file" W_LoadWadFile "$wad"
        check_count "$file" Info_ValueForKey "$info"
        check_count "$file" VM_InfoKey "$info"
        check_count "$file" localinfo 0
        check_count "$file" HWNET_Init "$hw"
        if [ "$target" = hwsv ]; then h2=0; hwspawn=1; else h2=1; hwspawn=0; fi
        check_count "$file" net_message 1
        check_count "$file" MSG_WriteStringCmd "$wad"
        check_count "$file" hw_net_message "$wad"
        for sym in net_from net_local_adr net_loopback_adr net_drop; do
            check_count "$file" "hw_$sym" "$wad"
            check_count "$file" "$sym" "$((1 - h2))"
        done
        for sym in LOG_Init LOG_Close LOG_Print con_debuglog; do
            check_count "$file" "$sym" "$h2"
        done
        for sym in R_AnimateLight R_DlightMark_Shared R_DlightMark_NewMap R_DlightSurfaceOrigin \
                   r_lerplightstyles r_flatlightstyles CL_TrySetupIntermission vorbis_codec wav_codec mp3_codec flac_codec S_CodecInit S_CodecShutdown S_CodecReadStream MIDI_Init MIDI_Cleanup S_LoadSound Chase_Init Chase_Update chase_active \
                   CDAudio_Init CDAudio_Play CDAudio_Stop CDAudio_Pause CDAudio_Resume CDAudio_Shutdown CDAudio_Update \
                   S_Init S_Startup S_Update S_StartSound S_PrecacheSound S_StopAllSounds S_RawSamples \
                   BGM_PlayMapMusic BGM_Init BGM_Shutdown BGM_Update BGM_PlayCDtrack BGM_Stop; do
            check_count "$file" "$sym" "$wad"
        done
        for sym in Sys_fopen Sys_open Sys_FileMTime Sys_GetExeDir Host_ClearStrings; do
            check_count "$file" "$sym" 1
        done
        for sym in CFG_OpenConfig CFG_CloseConfig CFG_ReadCvars LOC_Init LOC_Format; do
            check_count "$file" "$sym" "$h2"
        done
        for sym in Draw_ApplyCharsetVariant Charset_Remap Game_ClassAvailable Game_NextClass game_classes color_offsets TextEff_FrameName EnvMap_NormalMatrix WaterReflect_Oblique \
                   GL_MatrixMode GL_LoadIdentity GL_PushMatrix GL_PopMatrix GL_Translatef GL_Rotatef GL_Scalef GL_Ortho GL_Frustum GL_LoadMatrixf GL_GetModelview GL_GetProjection GL_GetMVP Mat4_Identity Mat4_Multiply Mat4_ApplyTranslation Mat4_Transpose4x3 \
                   RTL_ParseEntities RTL_ImportLights RTL_Contribution RTL_BrushCasts \
                   Mod_SynthPlaceholderMDL MD3_LoadMesh MD3_DecodeNormal MD5_LoadMesh \
                   CL_ClearStrings CL_LoadGameStrings CL_LoadPuzzleStrings CL_FindPuzzleString CL_LoadInfoStrings CL_GetInfoString; do
            check_count "$file" "$sym" "$wad"
        done
        for sym in sv_areanodes sv_physics_walk sv_debugmovestep sv_maxvelocity sv_stopspeed sv_flypitch sv_walkpitch sv_gravity sv_friction \
                   host_byteorder host_bigendian ByteOrder_Init DetectByteorder; do
            check_count "$file" "$sym" 1
        done
        for sym in sv_edgefriction sv_altnoclip sv_idealpitchscale sv_idealrollscale sv_nostep sv_gameplayfix_elevators sv_freezenonclients; do
            check_count "$file" "$sym" "$h2"
        done
        # H2 movement and HW physics supply different speed defaults.
        for sym in sv_maxspeed sv_accelerate; do
            check_count "$file" "$sym" 1
        done
        for sym in sv_spectatormaxspeed sv_airaccelerate sv_wateraccelerate sv_waterfriction sv_mintic sv_maxtic; do
            check_count "$file" "$sym" "$((1-h2))"
        done
        for sym in pmove movevars onground waterlevel watertype player_mins player_maxs player_maxs_crouch beast_mins beast_maxs; do
            check_count "$file" "$sym" "$hw"
        done
        check_count "$file" SV_SetMoveVars "$((1-h2))"
        check_count "$file" HWCL_TryReadServerData "$wad"
        if [ "$file" = "$archive" ]; then
            check_count "$archive" Host_Init "$h2"
            check_count "$archive" Host_Shutdown "$h2"
            if [[ $target == h2ded ]]; then
                check_count "$archive" Host_DedicatedError 1
                check_count "$archive" Host_PrintTargets 1
                check_count "$archive" Host_PrintText 1
            fi
            for sym in VM_PrintRecord VM_BroadcastPrint VM_WriteText VM_WriteLightStyle VM_WriteAmbient; do
                check_count "$file" "$sym" 1
            done
            for sym in WINS_Init WINS_Read winsock_initialized WinMain Sys_GetUTF8Argv WebCanvas_Present; do
                check_count "$file" "$sym" 0
            done
            for sym in main HW_SysFatal Sys_Quit Sys_ConsoleInput Sys_PrintTerm Sys_mkdir Sys_rmdir \
                       Sys_rename Sys_unlink Sys_FileType Sys_filesize Sys_CopyFile Sys_FindFirstFile \
                       Sys_FindNextFile Sys_FindClose Sys_ListDirectories Sys_DoubleTime; do
                check_count "$file" "$sym" 1
            done
            check_count "$file" Sys_DateTimeString 1
            check_count "$file" LauncherEnv_Restore "$wad"
            check_count "$file" LauncherEnv_Reapply "$wad"
            for sym in CL_TryParseServerMessage HWCL_FrameMsec HWCL_MovePacket \
                       cl_protocol LastServerMessageSize player_models \
                       VM_TryLoadCSQC csqc_active csqc_builtins cl_nocsqc \
                       CL_TryParseTEnt CL_TryPrecacheTEntSounds cl_truelightning \
                       HWCL_TryParseTempEntity \
                       HWCL_StepPuff \
                       CL_ClearEffects \
                       CL_TryParseEffect CL_TryParseHWEffect CL_EndEffect CL_EffectMissileEntity CL_TryUpdateEffects \
                       CL_TryMultiHWEffect CL_EndHWEffect CL_TurnHWEffect CL_UpdateHWEffect \
                       HWCL_BuildMove HWCL_PredPrepareMove HWCL_PredFinishMove \
                       HWCL_PredPacket \
                       HWCL_PredResetLevel HWCL_PrepareMovePacket HWCL_PredDelivery \
                       HWCL_PredFlags HWCL_PredReset HWCL_PredChoke HWCL_PredWireCmd HWCL_PredRecord HWCL_PredAck \
                       HWCL_PredStartFrame HWCL_PredAdvanceFrame \
                       HWCL_PredBegin HWCL_PredResume HWCL_PredDrawStep \
                       HWCL_PrepareSingle HWCL_PredReach HWCL_PredBuildPhysents \
                       HWCL_PredSelectSolids h2_mod_find h2_mod_clear \
                       CL_VisEdictsForRender CL_AllocDlight CL_DecayLights CL_SetLightstyle CL_PlayMapMusic \
                       CL_BuildMove CL_LatchFixAngle CL_RestoreFixAngle \
                       cl cl_efrags cl_entities cl_static_entities cl_lightstyle cl_dlights cl_numvisedicts cl_visedicts \
                       cl_name cl_color cl_playerclass cl_nolerp cl_shownet freelook sensitivity mwheelthreshold r_lerpmove r_dlight_profiles \
                       CL_InitInput CL_FixedSpeedChanged CL_GetButtonBits CL_GetImpulse CL_BaseMove CL_AdjustAngles CL_ClampPitch CL_MouseAccel CL_MouseLookActive \
                       V_ResetPitchDrift V_StartPitchDrift V_StopPitchDrift  v_centermove v_centerspeed v_centerrollspeed \
                       HWCL_TryPresentation V_ResetPunchAngle V_DecayPunchAngle V_ApplyPunchAngle v_punchangles \
                       cl_bob cl_bobcycle cl_bobup v_gunkick r_viewmodel_quake V_RenderView V_ParseDamage v_kicktime v_kickroll v_kickpitch \
                       v_bloodscreen r_bloodscreen r_bloodscreen_alpha r_bloodscreen_time crosshair crosshaircolor cl_crossx cl_crossy \
                       CL_Muzzle_Tips V_GunFovScale V_GunOffset cl_gun_fovscale cl_gun_x cl_gun_y cl_gun_z \
                       CL_Muzzle_SameLife CL_Muzzle_Remember CL_Muzzle_ResetHistory CL_Muzzle_ResetRemoved CL_Muzzle_Removed CL_Muzzle_TakeRemoved \
                       cl_muzzle cl_muzzle_time cl_muzzle_debug cl_muzzle_hw \
                       CL_Muzzle_Attack CL_Muzzle_ResetClocks mz_attacktime mz_hw_consumed mz_hw_rtt mz_hw_tetype mz_hw_tetime mz_hw_pmtype mz_hw_pmtime \
                       CL_Muzzle_HWSent CL_Muzzle_FiringEye CL_Muzzle_PoolClock \
                       V_Init cshift_empty V_UpdateColorShifts V_SetContentsColor V_UpdatePalette V_CalcBlend \
                       V_InitGamma gammatable ramps v_blend v_gamma v_contrast r_watercolor \
                       CL_MessageReceived HWCL_TryPacketArrival \
                       CL_InitPrintCommands CL_SendCmd CL_TrySignonReply Demo_Seek Demo_Poll Demo_StopPlayback CL_Record_f CL_PlayDemo_f CL_TimeDemo_f CL_Stop_f CL_DemoKeyframe CL_DemoKeys_Clear \
                       HWCL_NormalizeAddress HWCL_RecentServers \
                       HWCL_TryHandshake HWCL_TryCheckTimeout HWCL_SetPlayerName HWCL_SetPlayerClass HWCL_SetColors HWCL_ForwardCommand HWCL_TryReply \
                       HWCL_RequestSignon HWCL_TryChannelFrame HWCL_ProcessPacket HWCL_SendDrop \
                       HWCL_TryLoadSounds HWCL_TryLoadModels \
                       HWCL_TryServerMessage \
                       HWCL_TryNextCommand HWCL_TrySignonCommand HWCL_ResetPrecache HWCL_TryPrecacheList HWCL_ReadMoveVar \
                       HWCL_TryStepChunk \
                       HWCL_TryCancelDownload \
                       HWCL_TryCheckDownload HWCL_TryPrecacheDownloads HWCL_TrySkinDownloads \
                       HWCL_TryDownloadBlock HWCL_TryFinishDownload \
                       HWCL_TryFinishSignon HWCL_ParseMuzzleFlash \
                       HWCL_ClearTEntMapState HWCL_NextExplosion HWCL_FinishExplosion \
                       HWCL_TEntLive \
                       HWCL_TryGrenadeFragment \
                       HWCL_TryTrailSprite HWCL_TryTeleportPuff \
                       HWCL_TryGrenadeSound HWCL_TryGrenadePieces \
                       HWCL_TryMeteorWave HWCL_TryStepMeteor \
                       HWCL_StepShot \
                       HWCL_Camera HWCL_ApplyCamera HWCL_TryPlayerInfo \
                       HWCL_ResolvePackedModels HWCL_ProjectFlyers HWCL_BeginPackedMessage HWCL_PreparePackedFrame \
                       HWCL_ReadPackedRavens HWCL_ReadPackedMissiles \
                       HWCL_ReadPacketEntities HWCL_ReadBaseline HWCL_TryProjectPacket HWCL_NextEntity \
                       HWCL_FindOrigin \
                       HWCL_TryPredictionTrace HWCL_CommitSingle HWCL_PublishFrame \
                       CL_AliasHeader CL_AliasMesh CL_AliasFrame CL_TextureRead CL_LightPlan \
                       CL_BrushPlan CL_BrushFace CL_BrushLeaves CL_BrushTexinfo CL_BrushClips \
                       R_GLFrameNext R_SoftFrameNext SCR_FrameNext RenderVis_MarkLeaves RenderVis_WalkGL \
                       RenderVis_WalkSoft RenderVis_CullBox h2_rs_bind_pipeline h2_rs_brush h2_rs_sprite_alpha \
                       S_PaintChannels S_SetUnderwaterIntensity SND_InitScaletable S_DriversInit S_GetDriverList S_GetNullDriver \
                       hw_snd_driver hw_snd_schedule hw_snd_raw hw_bgm_next \
                       Sys_FlushTerm S_SDL_Init S_ALSA_Init hw_gl_open hw_gl_probe hw_gl_bootstrap hw_gl_core \
                       hw_gl_active_texture hw_gl_shaders hw_gl_framebuffers hw_gl_cache hw_gl_threads \
                       RG_VulkanMax2D RG_VulkanLargePointsAll \
                       IN_InputEvent IN_ActivateMouse IN_GPRumble hw_window_prepare hw_window_restart hw_window_resize \
                       HW_ModelLoad HW_ModelReload HW_MD5Bounds HW_LoadSprite \
                       Mat4_Copy Mat4_ApplyScale; do
                check_count "$file" "$sym" "$wad"
            done
            check_count "$file" Host_SubmitSave 0
            check_count "$file" sys_nostdout 1
            check_count "$file" sys_throttle "$wad"
            check_count "$file" isDedicated "$h2"
            check_count "$file" devlog "$hwspawn"
            check_count "$file" HW_UnixSilent 0
            check_count "$file" HW_UnixTicrate 0
            check_count "$file" FS_SharedConfigPath 0
            check_count "$file" QuakeFS_StoreRoot 0
            for sym in FS_MakePath_VA FS_MakePath_VABUF QuakeFS_GetBuffer QuakeFS_BufferLen QuakeFS_MakePathPrefix \
                       FS_ResolveCasePath FS_CaseKnownAbsent QuakeFS_CaseCacheFlush \
                       QuakeFS_TargetClientReset QuakeFS_TargetClientClearState QuakeFS_TargetClientReinit \
                       QuakeFS_TargetSetHwServerinfo QuakeFS_TargetHostError \
                       QuakeFS_TargetIsH2W QuakeFS_TargetIsH2WIntegrated QuakeFS_TargetHasClientCommands \
                       QuakeFS_TargetGameArgs QuakeFS_TargetVidLock QuakeFS_TargetShowList QuakeFS_TargetStartupScript \
                       QuakeFS_TargetBeginDisc QuakeFS_TargetEndDisc \
                       QuakeFS_TargetOldProtocolRequest QuakeFS_TargetGameUnusable QuakeFS_TargetHasConsole QuakeFS_TargetQuakeDataHint; do
                check_count "$file" "$sym" 0
            done
            check_count "$file" sv_autoload "$wad"
            for sym in Host_InitSave Host_ShutdownSave Host_IsSaving Host_DrainSaveError Host_WaitForSaveThread; do
                check_count "$file" "$sym" "$wad"
            done
            check_count "$file" Host_SnapshotSave 0
            check_count "$file" Host_SaveStep 0
            for sym in Host_GIPStep Host_SavegameComment Host_ReenterClients Host_TryReenterClients SaveGamestate LoadGamestate; do
                check_count "$file" "$sym" 0
            done
            check_count "$file" Host_ReadSaveTitle "$h2"
            check_count "$file" Host_PlanTicks "$h2"
            check_count "$file" Host_PhysInterval "$h2"
        fi
        check_count "$file" CL_ClearTEnts 0
        check_count "$file" CL_UpdateTEnts 0
        check_count "$file" Host_NextTick 0
        check_count "$file" Host_DriveTicks 0
        check_count "$file" Host_TryRenderFrame "$wad"
        check_count "$archive" cl_rollspeed 1
        check_count "$archive" cl_rollangle 1
        for sym in Host_Frame serverprofile host_framerate host_timescale Host_FilterTime; do
            check_count "$file" "$sym" "$h2"
        done
        check_count "$file" net_landrivers "$h2"
        check_count "$file" UDP_Init "$h2"
        check_count "$file" sv_protocol_userset "$h2"
        check_count "$file" sv_protocol "$h2"
        check_count "$file" sv_max_edicts 1
        check_count "$file" max_edicts "$h2"
        check_count "$file" localmodels "$h2"
        check_count "$file" SvMainHw_LocalModels 0
        check_count "$file" host_hunklevel 0
        check_count "$file" master_adr 0
        check_count "$file" sv_logfile "$hwspawn"
        check_count "$file" sv_fraglogfile "$hwspawn"
        for sym in PR_RegisterGameCvars sv_gamecode nomonsters gamecfg savedgamecfg \
                   scratch1 scratch2 scratch3 scratch4 saved1 saved2 saved3 saved4; do
            check_count "$file" "$sym" "$h2"
        done
        if [[ $h2 == 1 ]]; then
            for sym in sv svs current_skill sv_kingofhill sv_datagram_dropped info_mask info_mask2 \
                       sv_sound_distance sv_update_player sv_update_monsters sv_update_missiles \
                       sv_update_misc sv_netsort hexenwail_version sv_maxdatagram \
                       sv_cheats; do
                check_count "$file" "$sym" 1
            done
        fi
        check_count "$file" SV_RunClients 0
        check_count "$file" SV_TryRunClients 0
        for sym in SV_SetIdealPitch SV_ClientThink; do
            check_count "$file" "$sym" "$h2"
        done
        check_count "$file" NET_Init "$h2"
        check_count "$file" NET_Shutdown "$h2"
        for sym in SetNetTime NET_InitSocketPool NET_NewQSocket NET_FreeQSocket \
                   NET_QSocketGetTime NET_QSocketGetAddressString NET_Poll SchedulePollProcedure \
                   NET_CheckNewConnections NET_Close NET_GetMessage NET_SendMessage \
                   NET_MaxUnreliableMessage NET_IsLocalConnection NET_SendUnreliableMessage \
                   NET_CanSendMessage NET_SendToAll; do
            check_count "$file" "$sym" "$h2"
        done
        # Outbound connects and server browsing exist only in the client.
        if [ "$target" = hexenwail ]; then client=1; else client=0; fi
        check_count "$file" VM_CSQCBuiltin "$client"
        for sym in NET_Connect NET_Slist_f NET_SlistSort NET_SlistPrintServer NET_SlistPrintServerName; do
            check_count "$file" "$sym" "$client"
        done
        for sym in Datagram_Init Datagram_Shutdown Datagram_Close Datagram_Listen Datagram_CheckNewConnections \
                   Datagram_GetMessage Datagram_SendMessage Datagram_SendUnreliableMessage \
                   Datagram_CanSendMessage Datagram_CanSendUnreliableMessage; do
            check_count "$file" "$sym" "$h2"
        done
        for sym in Pmove_Init PlayerMove PM_InitBoxHull PM_HullPointContents PM_PointContents PM_TestPlayerPosition PM_PlayerMove; do
            check_count "$file" "$sym" "$hw"
        done
        if [ "$target" = hexenwail ]; then loop=1; else loop=0; fi
        check_count "$file" Loop_Init "$loop"
        check_count "$file" Datagram_SearchForHosts "$loop"
        check_count "$file" Datagram_Connect "$loop"
        check_count "$file" SV_RecursiveHullCheck 1
        check_count "$file" SV_HullPointContents 1
        check_count "$file" SV_HullForEntity 1
        check_count "$file" SV_InitBoxHull 1
        if [ "$variant" = client ] && [ "$file" = "$archive" ]; then
            check_count "$file" World_TryLinkEdict 1
        else
            check_count "$file" SV_LinkEdict 1
        fi
        check_count "$file" SV_UnlinkEdict 1
        check_count "$file" SV_ClearWorld 1
        check_count "$file" SV_Move 1
        check_count "$file" SV_PointContents 1
        check_count "$file" SV_TestEntityPosition 1
        # Hexen II's sv_main.c ports (#469): the client's listen server and
        # h2ded only.  hwsv has no SV_MaxSounds at all
        check_count "$file" SV_MaxSounds "$h2"
        check_count "$file" SV_PrepareClientEntities "$h2"
        # Same exported names, different encoders for H2 and HexenWorld.
        for sym in SV_StartParticle SV_StartParticle2 SV_StartParticle3 SV_StartParticle4 \
                   SV_StopSound SV_UpdateSoundPos; do
            check_count "$file" "$sym" 1
        done
        check_count "$file" SvMain_TryCreateBaseline "$h2"
    done
    check_count "$binary" SV_StartSound 1
    check_count "$binary" Host_ClearMemory "$h2"
    check_count "$binary" Host_ShutdownServer "$h2"
    check_count "$binary" Host_Quit_f "$h2"
    check_count "$archive" Host_MarkLevelMemory "$h2"
    if [ "$variant" = client ]; then
        check_count "$archive" SV_TryStartSound 1
        check_count "$archive" Host_TryClearMemory 1
        check_count "$archive" Host_TryShutdownServer 1
        check_count "$archive" Host_TryQuit 1
        check_count "$archive" Host_RecoverError 1
        check_count "$archive" Host_RecoverEndGame 1
        check_count "$archive" Host_WriteConfiguration 1
        check_count "$archive" Host_TrySaveGameToName 0
        for sym in Host_TrySavegame Host_TryLoadgame Host_TryDeleteSave; do
            check_count "$archive" "$sym" 1
        done
        check_count "$archive" Host_TryReconnect 1
        check_count "$archive" CL_TryNextDemo 1
        check_count "$archive" CL_TryDisconnect 1
        check_count "$archive" CL_TryClearState 1
        check_count "$archive" CL_TestFixtureAllowed 1
        check_count "$archive" cl_confirmquit 1
        check_count "$archive" Host_Viewmodel_f 1
        check_count "$archive" Host_Viewframe_f 1
        check_count "$archive" Host_Viewnext_f 1
        check_count "$archive" Host_Viewprev_f 1
        check_count "$archive" Host_Create_f 1
        check_count "$archive" SV_TryReserveSignonSpace 1
    else
        check_count "$archive" SV_StartSound 1
        for sym in Host_Savegame_f Host_Loadgame_f Host_DeleteSave_f; do
            check_count "$archive" "$sym" "$h2"
        done
        check_count "$archive" Host_ClearMemory "$h2"
        check_count "$archive" Host_ShutdownServer "$h2"
        check_count "$archive" Host_Quit_f "$h2"
        check_count "$archive" SV_ReserveSignonSpace "$h2"
    fi
    check_count "$binary" SV_ReserveSignonSpace "$h2"
    # SV_UserInit is every archive's: Hexen II's sv_input_h2.rs, HexenWorld's
    # sv_ucmd_hw.rs (#1151).  The client send loop and client data block are
    # every archive's too: Hexen II's sv_main_datagram.rs, HexenWorld's
    # sv_send_hw.rs.
    check_count "$archive" SV_UserInit 1
    check_count "$binary" SV_UserInit 1
    # #1151: HexenWorld's client commands and message execution are hwsv's
    # archive's alone.
    if [ "$target" = hwsv ]; then hwucmd=1; else hwucmd=0; fi
    for sym in SV_ExecuteUserCommand SV_ExecuteClientMessage; do
        check_count "$archive" "$sym" "$hwucmd"
        check_count "$binary" "$sym" "$hwucmd"
    done
    # #1171: HexenWorld alone registers its operator commands here.
    check_count "$archive" SV_InitOperatorCommands "$hwucmd"
    check_count "$binary" SV_InitOperatorCommands "$hwucmd"
    check_count "$archive" SV_WriteClientdataToMessage 1
    check_count "$binary" SV_WriteClientdataToMessage 1
    check_count "$binary" SV_SendClientMessages 1
    if [ "$variant" = client ]; then
        check_count "$archive" SV_TrySendClientMessages 1
        check_count "$archive" SV_TryDropClient 1
    else
        check_count "$archive" SV_SendClientMessages 1
        check_count "$archive" SV_DropClient 1
    fi
    # the connect/signon port (#469 slice D): the archive carries these in the
    # Hexen II targets only.  hwsv's has none of them except SV_ModelIndex,
    # which is HexenWorld's own, sv_spawn_hw.rs's since #1136; every target
    # gets exactly one SV_ModelIndex from its archive.
    for sym in SV_CheckForNewClients SV_ModelIndex SV_SendSignonBuffer SV_SendServerinfo; do
        case "$sym" in SV_ModelIndex) want=1 ;; *) want=$h2 ;; esac
        check_count "$archive" "$sym" "$want"
        check_count "$binary" "$sym" "$want"
    done
    # #1136: HexenWorld's sv_init.c.  SV_FlushSignon is hwsv's archive's
    # alone (Hexen II's signon is slice D's SV_ReserveSignonSpace); the
    # harness doors are in no other archive.
    for sym in SV_FlushSignon SvSpawnHw_CalcPHS SvSpawnHw_CreateBaseline; do
        check_count "$archive" "$sym" "$hwspawn"
        check_count "$binary" "$sym" "$hwspawn"
    done
    # #1674: the effect operations return a status; only the C adapters
    # own the public QC entry points and may call PR_RunError.
    if nm -u "$archive" 2>/dev/null | grep -E ' U PR_RunError$' >/dev/null; then
        echo "FAIL: $archive calls PR_RunError directly" >&2
        exit 1
    fi
    for sym in SV_ParseEffect SV_UpdateEffects SV_SendEffect SV_ParseMultiEffect; do
        case "$sym" in SV_ParseEffect) want=1 ;; SV_UpdateEffects) want=$h2 ;; *) want=$hwspawn ;; esac
        check_count "$archive" "$sym" 0
        check_count "$binary" "$sym" "$want"
    done
    for sym in SV_SaveEffects SV_LoadEffects; do
        check_count "$archive" "$sym" 0
        check_count "$binary" "$sym" "$hwspawn"
    done
    check_count "$archive" SvEffectPool 0
    check_count "$binary" SvEffectPool 1
    for sym in SvEffect_Parse SvEffect_Save SvEffect_Load SvEffect_Diagnostic; do
        check_count "$archive" "$sym" 1
        check_count "$binary" "$sym" 1
    done
    for sym in SvEffect_Send SvEffect_ParseMulti SV_GetMultiEffectId SV_setseed SV_seedrand; do
        check_count "$archive" "$sym" "$hwspawn"
        check_count "$binary" "$sym" "$hwspawn"
    done
    check_count "$archive" SvEffectHw_TargetFacts 0
    check_count "$binary" SvEffectHw_TargetFacts "$hwspawn"
    # E1 / slice E: the inventory and savegame helpers (#469).  The Hexen II
    # archives carry all eight; hwsv's carries only HexenWorld's own
    # SV_GetLevelname and SV_SaveSpawnparms (sv_spawn_hw.rs, #1136).
    for sym in SV_ParseWorldspawnSky SV_ClientInventoryPage INV_UpdateExItem SV_GetLevelname \
        SV_SaveSpawnparms INV_WritePage SV_TryLoadInventory INV_SavePages; do
        case "$sym" in SV_GetLevelname|SV_SaveSpawnparms) want=1 ;; *) want=$h2 ;; esac
        check_count "$archive" "$sym" "$want"
        check_count "$binary" "$sym" "$want"
    done
    for sym in SV_BeginRedirect sv_redirected SvRedirectHw_Next SvRedirectHw_Packet; do
        check_count "$archive" "$sym" "$hwspawn"
        check_count "$binary" "$sym" "$hwspawn"
    done
    check_count "$archive" SV_EndRedirect 0
    check_count "$binary" SV_EndRedirect "$hwspawn"
    # The client resolves the public ABI in C after a checked Rust return.
    if [ "$variant" = client ]; then
        check_count "$archive" SV_TrySpawnServer 1
    else
        check_count "$archive" SV_SpawnServer 1
    fi
    check_count "$binary" SV_SpawnServer 1
    # slice F: SV_Init is the archive's in the Hexen II targets
    # (sv_main_init.rs); SV_Edicts is Hexen II's alone.  Slice I2: hwsv's
    # SV_Init is its archive's too (sv_main_hw.rs, HexenWorld's), so every
    # archive and every binary has exactly one.
    check_count "$archive" SV_Init 1
    check_count "$binary" SV_Init 1
    check_count "$archive" SV_Edicts "$h2"
    check_count "$binary" SV_Edicts "$h2"
    check_count "$archive" Host_CopyFiles 0
    for sym in host_client sv_player host_parms host_initialized realtime host_frametime developer hostname \
               fraglimit timelimit teamplay samelevel noexit skill coop deathmatch randomclass sv_aim sv_ce_scale sv_ce_max_size \
               max_temp_edicts sv_gameplayfix_random pr_checkextension; do
        check_count "$archive" "$sym" 1
        check_count "$binary" "$sym" 1
    done
    if [[ $h2 == 1 ]]; then
        for sym in Host_PrintClient Host_PrintAll Host_StuffClient \
                   Host_God_f Host_Notarget_f Host_Noclip_f Host_Fly_f Host_Give_f Host_Pause_f \
                   Host_Say_f Host_Say_Team_f Host_Tell_f Host_Kick_f Host_Kill_f Host_Map_f Host_PreSpawn_f Host_Spawn_f Host_Begin_f \
                   Host_Restart_f Host_Changelevel_f Host_Changelevel2_f \
                   Host_Name_f Host_Class_f Host_Color_f \
                   Host_Status_f Host_Ping_f Host_DeleteSave Host_RemoveGIPFiles Host_InitLocal sys_ticrate map_checks campaign horde pausable; do
            check_count "$archive" "$sym" 1
            check_count "$binary" "$sym" 1
        done
    fi
    check_count "$archive" Host_GetConsoleCommands "$h2"
    check_count "$binary" Host_GetConsoleCommands "$h2"
    # slice G1: HexenWorld's sv_ents.c fat PVS and packed updates are hwsv's
    # archive's alone; Hexen II's fat PVS is private to sv_main_ents.rs.
    if [ "$target" = hwsv ]; then hwents=1; else hwents=0; fi
    check_count "$archive" SV_ReplayCommands "$hwents"
    check_count "$binary" SV_ReplayCommands "$hwents"
    # HW delivery publishes its mask inside Rust; Siege counts belong to QC.
    for sym in clients_multicast defLosses attLosses; do
        check_count "$binary" "$sym" 0
    done
    # Slice G2 owns packet entities and the per-map alpha field offset.
    # Slice G3 likewise: the inventory update.  Slice G4 likewise: the player
    # and entity frame, which hwsv's own C defined before (sv_ents.c, gone).
    for sym in SV_Multicast SV_MulticastSpecific SV_StartRainEffect \
            SV_FindModelNumbers SV_SendMessagesToAll \
            sv_playermodel sv_magicmissmodel sv_ravenmodel sv_raven2model \
            SV_FatPVS SV_AddMissileUpdate SV_EmitPackedEntities SV_ClearPackedEntities \
            SV_ResolveAlphaField SV_EmitPacketEntities SV_WriteInventory \
            SV_WriteEntitiesToClient; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    check_count "$archive" sv_alpha_field_ofs "$hwents"
    check_count "$binary" sv_alpha_field_ofs "$hwents"
    # Slice H1 likewise: HexenWorld's sv_main.c scoreboard and userinfo
    # functions, which hwsv's own C defined before.  Hexen II has none.
    for sym in SV_CalcPing SV_FullClientUpdate SV_ExtractFromUserinfo; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    # Slice H2 likewise: the packet filtering, static in hwsv's sv_main.c
    # before, and its filterban cvar, data the archive defines for
    # SV_InitLocal to register.
    for sym in SV_AddIP_f SV_RemoveIP_f SV_ListIP_f SV_WriteIP_f SV_SendBan \
        SV_FilterPacket filterban; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    # Slice H3 likewise: the connectionless packet entry points, static in
    # hwsv's sv_main.c before, and the rcon_password cvar; and slice H4b's
    # SVC_DirectConnect, which SV_ConnectionlessPacket calls and hwsv's own C
    # defined until then.
    for sym in SV_ConnectionlessPacket SV_CheckLog rcon_password SVC_DirectConnect; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    # Slice H4a likewise: the frame helpers, static in hwsv's sv_main.c
    # before, and the four cvars.
    for sym in SV_CheckTimeouts SV_GetConsoleCommands SV_CheckVars \
        timeout zombietime password spectator_password; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    check_count "$binary" SV_DropClient 1
    # Slice H4c likewise: the server frame, which hwsv's own C defined
    # before; its packet reader, static there, is private to the Rust.
    check_count "$archive" SV_Frame "$hwents"
    check_count "$binary" SV_Frame "$hwents"
    check_count "$binary" SV_ReadPackets 0
    # Slice I1 likewise: the master heartbeat, final message, shutdown and
    # network init, which hwsv's own C defined before; Master_Shutdown,
    # static there, is private to the Rust.
    for sym in Master_Heartbeat SV_FinalMessage SV_Shutdown SV_InitNet; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    check_count "$binary" Master_Shutdown 0
    for sym in damageScale shyRespawn spartanPrint meleeDamScale manaScale \
        tomeMode tomeRespawn w2Respawn altRespawn fixedLevel autoItems dmMode \
        easyFourth patternRunner spawn; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    # Only hwsv registers the download and visibility settings.
    for sym in allow_download allow_download_skins allow_download_models \
        allow_download_sounds allow_download_maps sv_phs sv_namedistance sv_highchars maxclients maxspectators; do
        check_count "$archive" "$sym" "$hwents"
        check_count "$binary" "$sym" "$hwents"
    done
    # Slice I2: SV_Init is counted with slice F's above; SV_InitLocal and
    # SV_Callback_Serverinfo, static in hwsv's sv_main.c before, are private
    # to the Rust in every binary. The C adapter supplies the shared facts.
    check_count "$binary" SV_InitLocal 0
    check_count "$binary" SV_Callback_Serverinfo 0
    check_count "$archive" SvMainHw_TargetFacts 0
    check_count "$binary" SvMainHw_TargetFacts "$hwents"
    # #1152: Hexen II's effect update and light styles are H2-only.
    check_count "$archive" SV_LoadLightstyles 0
    check_count "$binary" SV_LoadLightstyles 0
    for sym in SvEffect_Update SvEffect_LoadLightstyles; do
        check_count "$archive" "$sym" "$h2"
        check_count "$binary" "$sym" "$h2"
    done
    # Test-only C/Rust layout probes must not ship in engine builds.
    for sym in '(SvEffectH2|SvCcmdsHw|SvUcmdHw|SvSpawnHw)_(RustLayout|RustFactsSize|TargetFactsSize)' ServerLayoutMatches; do
        check_count "$archive" "$sym" 0
        check_count "$binary" "$sym" 0
    done
    check_count "$archive" SvEffectH2_TargetFacts 0
    check_count "$binary" SvEffectH2_TargetFacts "$h2"
    # The hull traces' fatal path names the target's own error function: the
    # hwsv archive must reach SV_Error (world_trace_hw) and the other two must
    # not, since only hwsv defines it -- an archive that did would fail to
    # link there, or silently report through the wrong path (#455).
    sv_error_refs=$(nm -u "$archive" 2>/dev/null | grep -cE ' U SV_Error$' || true)
    if [ "$target" = hwsv ]; then want_sv_error=1; else want_sv_error=0; fi
    if [ "$(( sv_error_refs > 0 ))" -ne "$want_sv_error" ]; then
        echo "FAIL: $variant archive references SV_Error $sv_error_refs time(s); expected $([ "$want_sv_error" = 1 ] && echo 'at least once' || echo none)" >&2
        exit 1
    fi
    echo "  $target: exactly one $variant archive; correct features and symbol ownership"
    # Only the harnesses compile the original data and control paths.
    stray=$(find "$build/CMakeFiles/$target.dir" \
        \( -name 'pmove.c.o' -o -name 'pmovetst.c.o' -o -name 'net_main_original.c.o' \
           -o -name 'world.c.o' -o -name 'sv_phys.c.o' -o -name 'pmove_target.c.o' -o -name 'pmovetst_target.c.o' \
           -o -name 'q_endian.c.o' -o -name 'bspx.c.o' \
           -o -name 'zone_target.c.o' -o -name 'cmd_target.c.o' -o -name 'debuglog.c.o' \
           -o -name 'net_udp_hw_target.c.o' -o -name 'net_chan_target.c.o' \
           -o -name 'r_lightstyles.c.o' -o -name 'r_dlightmark.c.o' -o -name 'snd_wave.c.o' -o -name 'snd_mp3tag.c.o' -o -name 'snd_mp3.c.o' \
           -o -name 'snd_flac.c.o' -o -name 'snd_umx.c.o' -o -name 'snd_codec.c.o' \
           -o -name 'view.c.o' -o -name 'cl_tent.c.o' -o -name 'pr_csqc.c.o' \
           -o -name 'cl_csqc.c.o' -o -name 'cl_parse.c.o' -o -name 'cl_demo_target.c.o' \
           -o -name 'snd_mix.c.o' -o -name 'snd_sys.c.o' -o -name 'cl_inlude.c.o' -o -name 'cl_main.c.o' \
           -o -name 'snd_dma.c.o' -o -name 'bgmusic.c.o' \
           -o -name 'snd_alsa.c.o' -o -name 'snd_sdl.c.o' -o -name 'snd_opus.c.o' \
           -o -name 'snd_vorbis.c.o' -o -name 'snd_xmp.c.o' -o -name 'snd_mem.c.o' -o -name 'chase.c.o' -o -name 'sv_quakestats.c.o' \
           -o -name 'midi_nul.c.o' -o -name 'midi_fluid.c.o' -o -name 'soundfont.c.o' -o -name 'snd_timidity.c.o' \
           -o -name 'host_string.c.o' -o -name 'cl_string.c.o' -o -name 'game_rules.c.o' \
           -o -name 'sys_fopen.c.o' -o -name 'sys_exedir.c.o' -o -name 'cfgfile.c.o' \
           -o -name 'localization.c.o' -o -name 'loc_core.c.o' -o -name 'texteff.c.o' \
           -o -name 'envmap.c.o' -o -name 'waterreflect.c.o' -o -name 'draw_charset.c.o' -o -name 'gl_matrix.c.o' -o -name 'r_rtlights_parse.c.o' -o -name 'mod_placeholder.c.o' -o -name 'md3mesh.c.o' -o -name 'md5mesh.c.o' \
           -o -name 'cl_demo.c.o' -o -path '*/rust/*/tests/*.c.o' \
           -o -name 'net_dispatch_original.c.o' -o -name 'sv_user_replay.c.o' \
           -o -name 'net_dgrm.c.o' -o -name 'net_dgrm_original.c.o' \) -print -quit)
    if [ -n "$stray" ]; then
        echo "FAIL: $target compiled retired C source $stray" >&2
        exit 1
    fi
done

# Three physically distinct output and Cargo target directories are required
# even when the same native build runs the Cargo recipes concurrently.
for variant in client h2ded hwsv; do
    [ -d "$build/rust/target-$variant/release" ] || {
        echo "FAIL: no isolated Cargo output for $variant" >&2; exit 1;
    }
done
# The small entity replay library doesn't include live client storage.
# Exercise persistent ownership and expiry against the actual client archive.
cc -std=gnu11 -O2 -Werror -UNDEBUG -ffunction-sections -fdata-sections -DGLQUAKE -DH2W_INTEGRATED \
    -I"$root/engine/hexen2" -I"$root/engine/h2shared" -I"$root/common" \
    "$root/engine/rust/cl_entities/tests/effect_pool.c" "$build/rust/client/libengine_rs.a" \
    -Wl,--gc-sections,--wrap=main -lm -o "$work/effect-pool"
"$work/effect-pool"

echo "PASS: one target-specific Rust staticlib per binary; no duplicate-runtime workaround"
