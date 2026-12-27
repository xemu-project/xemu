//
// xemu User Interface
//
// Copyright (C) 2020-2022 Matt Borgerson
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
#include "ui/xemu-notifications.h"
#include "i18n.hh"
#include "common.hh"
#include "main-menu.hh"
#include "menubar.hh"
#include "misc.hh"
#include "widgets.hh"
#include "monitor.hh"
#include "debug.hh"
#include "actions.hh"
#include "compat.hh"
#include "github-issue.hh"
#include "update.hh"
#include "../xemu-os-utils.h"

extern float g_main_menu_height; // FIXME

#ifdef CONFIG_RENDERDOC
bool g_capture_renderdoc_frame = false;
#endif

#if defined(__APPLE__)
#define SHORTCUT_MENU_TEXT(c) "Cmd+" #c
#else
#define SHORTCUT_MENU_TEXT(c) "Ctrl+" #c
#endif

void ProcessKeyboardShortcuts(void)
{
    if (IsShortcutKeyPressed(ImGuiKey_E)) {
        ActionEjectDisc();
    }

    if (IsShortcutKeyPressed(ImGuiKey_O)) {
        ActionLoadDisc();
    }

    if (IsShortcutKeyPressed(ImGuiKey_P)) {
        ActionTogglePause();
    }

    if (IsShortcutKeyPressed(ImGuiKey_R)) {
        ActionReset();
    }

    if (IsShortcutKeyPressed(ImGuiKey_Q)) {
        ActionShutdown();
    }

    if (ImGui::IsKeyPressed(ImGuiKey_GraveAccent)) {
        monitor_window.ToggleOpen();
    }

    if (ImGui::IsKeyPressed(ImGuiKey_F12)) {
        ActionScreenshot();
    }

    if (ImGui::IsKeyPressed(ImGuiKey_F11)) {
        xemu_toggle_fullscreen();
    }

#ifdef CONFIG_RENDERDOC
    if (ImGui::IsKeyPressed(ImGuiKey_F10) && nv2a_dbg_renderdoc_available()) {
        ImGuiIO& io = ImGui::GetIO();
        int num_frames = io.KeyShift ? 5 : 1;
        nv2a_dbg_renderdoc_capture_frames(num_frames, io.KeyCtrl);
    }
#endif
}

void ShowMainMenu()
{
    bool running = runstate_is_running();

    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu(_("Machine")))
        {
            if (ImGui::MenuItem(running ? _("Pause") : _("Resume"), SHORTCUT_MENU_TEXT(P))) ActionTogglePause();
            if (ImGui::MenuItem(_("Screenshot"), "F12")) ActionScreenshot();

            if (ImGui::BeginMenu(_("Snapshot"))) {
                if (ImGui::MenuItem(_("Create Snapshot"))) {
                    xemu_snapshots_save(NULL, NULL);
                    xemu_queue_notification(_("Created new snapshot"));
                }

                for (int i = 0; i < 4; ++i) {
                    char *hotkey = g_strdup_printf("Shift+F%d", i + 5);

                    char *load_name;
                    char *save_name;

                    assert(g_snapshot_shortcut_index_key_map[i]);
                    bool bound = *(g_snapshot_shortcut_index_key_map[i]) &&
                            (**(g_snapshot_shortcut_index_key_map[i]) != 0);

                    if (bound) {
                        load_name = g_strdup_printf(_("Load '%s'"), *(g_snapshot_shortcut_index_key_map[i]));
                        save_name = g_strdup_printf(_("Save '%s'"), *(g_snapshot_shortcut_index_key_map[i]));
                    } else {
                        load_name = g_strdup_printf(_("Load F%d (Unbound)"), i + 5);
                        save_name = g_strdup_printf(_("Save F%d (Unbound)"), i + 5);
                    }

                    ImGui::Separator();

                    if (ImGui::MenuItem(load_name, hotkey + sizeof("Shift+") - 1, false, bound)) {
                        ActionActivateBoundSnapshot(i, false);
                    }

                    if (ImGui::MenuItem(save_name, hotkey, false, bound)) {
                        ActionActivateBoundSnapshot(i, true);
                    }

                    g_free(hotkey);
                    g_free(load_name);
                    g_free(save_name);
                }

                ImGui::EndMenu();
            }

            ImGui::Separator();

            if (ImGui::MenuItem(_("Eject Disc"), SHORTCUT_MENU_TEXT(E))) ActionEjectDisc();
            if (ImGui::MenuItem(_("Load Disc..."), SHORTCUT_MENU_TEXT(O))) ActionLoadDisc();

            ImGui::Separator();

            if (ImGui::MenuItem(_("Settings..."))) g_main_menu.ShowSettings();

            ImGui::Separator();

            if (ImGui::MenuItem(_("Reset"), SHORTCUT_MENU_TEXT(R))) ActionReset();
            if (ImGui::MenuItem(_("Exit"), SHORTCUT_MENU_TEXT(Q))) ActionShutdown();
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu(_("View")))
        {
            int ui_scale_idx;
            if (g_config.display.ui.auto_scale) {
                ui_scale_idx = 0;
            } else {
                ui_scale_idx = g_config.display.ui.scale;
                if (ui_scale_idx < 1) ui_scale_idx = 1;
                else if (ui_scale_idx > 2) ui_scale_idx = 2;
            }
            static const char *const ui_scales[] = { N_("Auto"), "1x", "2x" };
            if (TranslatedCombo(_("UI Scale"), &ui_scale_idx, ui_scales)) {
                if (ui_scale_idx == 0) {
                    g_config.display.ui.auto_scale = true;
                } else {
                    g_config.display.ui.auto_scale = false;
                    g_config.display.ui.scale = ui_scale_idx;
                }
            }

            static const char *const backends[] = {
                N_("Null"), "OpenGL",
#ifdef CONFIG_VULKAN
                "Vulkan",
#endif
            };
            TranslatedCombo(_("Backend"), &g_config.display.renderer, backends);

            int rendering_scale = nv2a_get_surface_scale_factor() - 1;
            if (ImGui::Combo(_("Int. Resolution Scale"), &rendering_scale,
                             "1x\0"
                             "2x\0"
                             "3x\0"
                             "4x\0"
                             "5x\0"
                             "6x\0"
                             "7x\0"
                             "8x\0"
                             "9x\0"
                             "10x\0")) {
                nv2a_set_surface_scale_factor(rendering_scale + 1);
            }

            static const char *const display_modes[] = { N_("Center"), N_("Scale"), N_("Stretch") };
            TranslatedCombo(_("Display Mode"), &g_config.display.ui.fit, display_modes);
            ImGui::SameLine();
            HelpMarker(_("Controls how the rendered content should be scaled "
                         "into the window"));
            static const char *const filters[] = { N_("Linear"), N_("Nearest") };
            TranslatedCombo(_("Filter Method"), &g_config.display.filtering, filters);
            static const char *const ratios[] = { N_("Native"), N_("Auto"), "4:3", "16:9" };
            TranslatedCombo(_("Aspect Ratio"), &g_config.display.ui.aspect_ratio, ratios);
            if (ImGui::MenuItem(_("Fullscreen"), "F11",
                                xemu_is_fullscreen(), true)) {
                xemu_toggle_fullscreen();
            }

            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu(_("Debug")))
        {
            ImGui::MenuItem(_("Monitor"), "~", &monitor_window.is_open);
            ImGui::MenuItem(_("Audio"), NULL, &apu_window.m_is_open);
            ImGui::MenuItem(_("Video"), NULL, &video_window.m_is_open);
#ifdef CONFIG_RENDERDOC
            if (nv2a_dbg_renderdoc_available()) {
                ImGui::MenuItem(_("RenderDoc: Capture"), NULL, &g_capture_renderdoc_frame);
            }
#endif
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu(_("Help")))
        {
            if (ImGui::MenuItem(_("Help"), NULL)) {
                SDL_OpenURL("https://xemu.app/docs/getting-started/");
            }

            ImGui::MenuItem(_("Report Compatibility..."), NULL,
                            &compatibility_reporter_window.is_open);

            ShowReportGitHubIssueMenuItem();
#if defined(_WIN32)
            ImGui::MenuItem(_("Check for Updates..."), NULL, &update_window.is_open);
#endif

            ImGui::Separator();
            if (ImGui::MenuItem(_("About"))) g_main_menu.ShowAbout();
            ImGui::EndMenu();
        }

        g_main_menu_height = ImGui::GetWindowHeight();
        ImGui::EndMainMenuBar();
    }
}
