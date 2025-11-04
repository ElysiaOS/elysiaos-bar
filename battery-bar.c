// Compile with:
// gcc -o battery-bar battery-bar.c `pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0` -lm

#define _DEFAULT_SOURCE
#include <gtk/gtk.h>
#include <gtk-layer-shell/gtk-layer-shell.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <time.h>
#include <locale.h>
#include <signal.h>
#include <sys/wait.h>
#include "tray-apps.h"
#include "wifi-module.h"
#include "temp-module.h"
#include "volume-module.h"
#include "brightness-module.h"
#include "bluetooth-module.h"
#include "window-module.h"

// Center module structure for time/date and music
typedef struct {
    GtkWidget *window;
    GtkWidget *center_container;
    GtkWidget *time_label;
    GtkWidget *music_label;
    GtkWidget *music_icon;
    char current_track[256];
    char current_artist[256];
    char current_status[16];
    char display_track[128]; // For cycling display (larger for UTF-8)
    int track_offset; // For cycling animation
    char last_status[16]; // To track status changes
    guint center_update_timer;
    guint music_cycle_timer;
} CenterModule;

typedef struct {
    GtkWidget *window;
    GtkWidget *main_box;
    GtkWidget *settings_icon;
    GtkWidget *battery_container;
    GtkWidget *overlay;
    GtkWidget *battery_icon;
    GtkWidget *text_box;
    GtkWidget *battery_label;
    GtkWidget *battery_percentage;
    GtkWidget *battery_bars_box;
    GtkWidget *battery_bars[8];
    CenterModule *center_module;
    
    // Module pointers
    WiFiModule *wifi_module;
    TemperatureModule *temp_module;
    VolumeModule *volume_module;
    BrightnessModule *brightness_module;
    BluetoothModule *bluetooth_module;
    WindowModule *window_module;
    
    int current_percentage;
    guint update_timer;
} BatteryBar;

// Separate structure for workspaces module
typedef struct {
    GtkWidget *window;
    GtkWidget *workspaces_container;
    GtkWidget *workspaces_main_box;
    GtkWidget *workspaces_second_row; // Second row (4-6)
    GtkWidget *workspaces_third_row;  // Third row (7-9)
    GtkWidget *workspaces_fourth_row; // Fourth row (10-12)
    GtkWidget *workspace_buttons[13]; // Only support workspaces 1-12 now
    gboolean workspaces_expanded;
    int current_workspace;
    int active_workspaces[16];
    int num_active_workspaces;
    guint workspaces_collapse_timeout_id; // NEW: collapse timeout id
    guint workspace_timer;
    gboolean in_special_workspace; // Track if currently in special workspace
} WorkspacesModule;

// Separate structure for tray module
typedef struct {
    GtkWidget *window;
    GtkWidget *tray_container;
} TrayModule;

// Separate structure for window module
typedef struct {
    GtkWidget *window;
    GtkWidget *window_container;
} WindowModuleWindow;


// Screen resolution scaling (accessible to other modules)
double screen_scale_factor = 1.0;
int screen_width = 1920;
int screen_height = 1080;

// Helper function to scale sizes based on screen resolution
int scale_size(int size) {
    return (int)(size * screen_scale_factor);
}

// Helper function to scale double values
double scale_size_double(double size) {
    return size * screen_scale_factor;
}

// Cached battery data for faster access
static int cached_percentage = 60;
static int cached_charging = 0;
static int cached_current = 0; // Current in microamps
static int cached_capacity = 4000; // Battery capacity in mAh
static time_t last_update = 0;
static const char* battery_path = NULL;
static gboolean device_has_battery = TRUE;

// Global workspaces module for immediate updates
static WorkspacesModule* global_workspaces = NULL;


// Global SNI watcher process ID
static GPid sni_watcher_pid = 0;

// Album waybar script management
static GPid album_script_pid = 0;
static guint album_script_timer = 0;
static char* album_script_path = NULL;
static char* album_script_lock_path = NULL;
static gboolean album_script_started = FALSE;

// Theme detection and management
typedef enum {
    THEME_LIGHT,
    THEME_DARK
} ThemeType;

static ThemeType current_theme = THEME_LIGHT;
static int current_variant = -1; // Cached variant: -1 = not set/error, 0 = ely, 1 = cyrene
static guint theme_check_timer = 0;

// Forward declarations
ThemeType detect_current_theme();
int detect_light_variant();
void update_workspace_display(WorkspacesModule* workspaces);
void update_workspace_display_full(WorkspacesModule* workspaces, gboolean query_hyprland);
void update_workspace_icons(WorkspacesModule* workspaces);
void update_center_display(CenterModule* center);
void get_music_info(CenterModule* center);
void get_time_date_info(CenterModule* center);
CenterModule* create_center_module();
void cleanup_center_module(CenterModule* center);
void on_center_clicked_simple(GtkWidget *widget, gpointer data);
gboolean on_center_right_clicked(GtkWidget *widget, GdkEventButton *event, gpointer data);
TrayModule* create_tray_module();
void cleanup_tray_module(TrayModule* tray);
WindowModuleWindow* create_window_module_window();
void cleanup_window_module_window(WindowModuleWindow* window);
ThemeType detect_current_theme();
void apply_css();
void update_power_menu_icon(BatteryBar *bar);
gboolean theme_check_timer_callback(gpointer data);
void start_album_script();
void stop_album_script();
gboolean album_script_monitor_timer(gpointer data);
void init_album_script_path();

// Initialize battery path once (support BAT0..BAT20). Sets device_has_battery accordingly.
void init_battery_path() {
    if (battery_path != NULL) {
        return;
    }

    for (int i = 0; i <= 20; i++) {
        char capacity_path[128];
        snprintf(capacity_path, sizeof(capacity_path), "/sys/class/power_supply/BAT%d/capacity", i);
        if (access(capacity_path, R_OK) == 0) {
            static char detected_battery[8];
            snprintf(detected_battery, sizeof(detected_battery), "BAT%d", i);
            battery_path = detected_battery;
            device_has_battery = TRUE;
            return;
        }
    }

    // No battery found
    battery_path = NULL;
    device_has_battery = FALSE;
}

// Initialize album script path and lock file path
void init_album_script_path() {
    if (album_script_path == NULL) {
        const char* home = g_get_home_dir();
        album_script_path = g_strdup_printf("%s/.config/hypr/Scripts/album_waybar.sh", home);
        album_script_lock_path = g_strdup_printf("/tmp/album_waybar.lock");
        printf("Album script path: %s\n", album_script_path);
        printf("Album script lock path: %s\n", album_script_lock_path);
    }
}

// Initialize screen scaling based on resolution
void init_screen_scaling() {
    printf("Initializing screen scaling...\n");
    
    GdkDisplay *display = gdk_display_get_default();
    if (display) {
        printf("Got display: %s\n", gdk_display_get_name(display));
        
        GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
        if (!monitor) {
            printf("Primary monitor not available, trying first monitor...\n");
            // Fallback: get the first monitor if primary is not available
            int n_monitors = gdk_display_get_n_monitors(display);
            printf("Number of monitors: %d\n", n_monitors);
            if (n_monitors > 0) {
                monitor = gdk_display_get_monitor(display, 0);
                printf("Got first monitor\n");
            }
        } else {
            printf("Got primary monitor\n");
        }
        
        if (monitor) {
            GdkRectangle geometry;
            gdk_monitor_get_geometry(monitor, &geometry);
            screen_width = geometry.width;
            screen_height = geometry.height;
            
            // Calculate scale factor based on width (1920 is our base resolution)
            screen_scale_factor = (double)screen_width / 1920.0;
            
            printf("Screen Resolution: %dx%d\n", screen_width, screen_height);
            printf("Scale Factor: %.3f\n", screen_scale_factor);
        } else {
            printf("Warning: Could not get any monitor, trying fallback method...\n");
            
            // Fallback: try to get resolution from environment or system
            const char *resolution_env = g_getenv("SCREEN_RESOLUTION");
            if (resolution_env) {
                int w, h;
                if (sscanf(resolution_env, "%dx%d", &w, &h) == 2) {
                    screen_width = w;
                    screen_height = h;
                    screen_scale_factor = (double)screen_width / 1920.0;
                    printf("Using resolution from environment: %dx%d\n", screen_width, screen_height);
                    printf("Scale Factor: %.3f\n", screen_scale_factor);
                } else {
                    printf("Invalid resolution format in SCREEN_RESOLUTION\n");
                }
            } else {
                printf("No SCREEN_RESOLUTION environment variable set\n");
            }
        }
    } else {
        printf("Warning: Could not get display, using default scale\n");
    }
}

// Fast battery reading function
int get_battery_percentage() {
    time_t now = time(NULL);
    
    // Only update if more than 1 second has passed (much faster than 30s)
    if (now - last_update > 1) {
        init_battery_path();
        if (!device_has_battery || battery_path == NULL) {
            // Desktop mode: no battery present
            cached_percentage = 100;
            cached_charging = 0;
            cached_current = 0;
            cached_capacity = 0;
            last_update = now;
            return cached_percentage;
        }

        char capacity_path[64];
        char status_path[64];
        char current_path[64];
        char charge_full_path[64];
        snprintf(capacity_path, sizeof(capacity_path), "/sys/class/power_supply/%s/capacity", battery_path);
        snprintf(status_path, sizeof(status_path), "/sys/class/power_supply/%s/status", battery_path);
        snprintf(current_path, sizeof(current_path), "/sys/class/power_supply/%s/current_now", battery_path);
        snprintf(charge_full_path, sizeof(charge_full_path), "/sys/class/power_supply/%s/charge_full", battery_path);
        
        // Read percentage
        FILE *fp = fopen(capacity_path, "r");
        if (fp != NULL) {
            if (fscanf(fp, "%d", &cached_percentage) != 1) {
                cached_percentage = 60; // fallback
            }
            fclose(fp);
        }
        
        // Read charging status
        fp = fopen(status_path, "r");
        if (fp != NULL) {
            char status[16];
            if (fscanf(fp, "%15s", status) == 1) {
                cached_charging = (strcmp(status, "Charging") == 0) ? 1 : 0;
            } else {
                cached_charging = 0;
            }
            fclose(fp);
        }
        
        // Read current
        fp = fopen(current_path, "r");
        if (fp != NULL) {
            if (fscanf(fp, "%d", &cached_current) != 1) {
                cached_current = 0; // fallback
            }
            fclose(fp);
        }
        
        // Read battery capacity (in microamp-hours, convert to mAh)
        fp = fopen(charge_full_path, "r");
        if (fp != NULL) {
            int capacity_microah;
            if (fscanf(fp, "%d", &capacity_microah) == 1) {
                cached_capacity = capacity_microah / 1000; // Convert to mAh
            } else {
                cached_capacity = 4000; // fallback
            }
            fclose(fp);
        }
        
        last_update = now;
    }
    
    return cached_percentage;
}

// Fast charging check using cached data
int is_battery_charging() {
    time_t now = time(NULL);
    
    // Update cache if needed
    if (now - last_update > 1) {
        get_battery_percentage(); // This will update the cache
    }
    
    if (!device_has_battery) return 0;
    return cached_charging;
}

// Get cached current value
int get_battery_current() {
    time_t now = time(NULL);
    
    // Update cache if needed
    if (now - last_update > 1) {
        get_battery_percentage(); // This will update the cache
    }
    
    if (!device_has_battery) return 0;
    return cached_current;
}

// Calculate time left in minutes
int calculate_time_left() {
    if (!device_has_battery) {
        return -1; // Unknown/not applicable for desktops
    }
    int percentage = get_battery_percentage();
    int current = get_battery_current();
    int charging = is_battery_charging();
    
    // If current is 0 or very small, can't calculate time
    if (abs(current) < 1000) { // Less than 1mA
        return -1; // Unknown
    }
    
    int time_minutes;
    
    if (charging) {
        // Time to full charge
        int remaining_percentage = 100 - percentage;
        if (remaining_percentage <= 0) {
            return 0; // Already full
        }
        // For charging, current is positive, calculate time based on remaining percentage
        int remaining_capacity_mah = (remaining_percentage * cached_capacity) / 100;
        int current_ma = current / 1000; // Convert microamps to milliamps
        if (current_ma > 0) {
            time_minutes = (remaining_capacity_mah * 60) / current_ma;
        } else {
            return -1; // Unknown
        }
    } else {
        // Time to empty - current is negative for discharge
        int remaining_capacity_mah = (percentage * cached_capacity) / 100;
        int current_ma = abs(current) / 1000; // Convert microamps to milliamps
        if (current_ma > 0) {
            time_minutes = (remaining_capacity_mah * 60) / current_ma;
        } else {
            return -1; // Unknown
        }
    }
    
    return time_minutes;
}

// Get music information using playerctl (OPTIMIZED - single call)
void get_music_info(CenterModule* center) {
    // Use a single playerctl call with -a flag to get all players
    FILE* fp = popen("playerctl -a metadata --format '{{playerName}}|{{artist}}|{{title}}|{{status}}' 2>/dev/null | head -1", "r");
    if (!fp) {
        strcpy(center->current_track, "NOTHING");
        strcpy(center->current_artist, "");
        strcpy(center->current_status, "Stopped");
        return;
    }
    
    char line[1024];
    if (fgets(line, sizeof(line), fp) != NULL && strlen(line) > 1) {
        // Parse the output: player|artist|title|status
        char* player = strtok(line, "|");
        char* artist = strtok(NULL, "|");
        char* title = strtok(NULL, "|");
        char* status = strtok(NULL, "|");
        
        if (player && artist && title && status) {
            // Remove newline from status
            status[strcspn(status, "\n")] = 0;
            
            // Only update if we found something playing or paused
            if (strcmp(status, "Playing") == 0 || strcmp(status, "Paused") == 0) {
                strncpy(center->current_artist, artist, sizeof(center->current_artist) - 1);
                strncpy(center->current_track, title, sizeof(center->current_track) - 1);
                strncpy(center->current_status, status, sizeof(center->current_status) - 1);
                
                center->current_artist[sizeof(center->current_artist) - 1] = '\0';
                center->current_track[sizeof(center->current_track) - 1] = '\0';
                center->current_status[sizeof(center->current_status) - 1] = '\0';
                
                pclose(fp);
                return;
            }
        }
    }
    pclose(fp);
    
    // No music found, set to nothing
    strcpy(center->current_track, "NOTHING");
    strcpy(center->current_artist, "");
    strcpy(center->current_status, "Stopped");
}

// Get current time and date
void get_time_date_info(CenterModule* center) {
    time_t now = time(NULL);
    struct tm* tm_info = localtime(&now);
    
    char time_str[64];
    char date_str[64];
    
    // Format time as "HH:MM AM/PM"
    strftime(time_str, sizeof(time_str), "%I:%M %p", tm_info);
    
    // Format date as "Mon DD"
    strftime(date_str, sizeof(date_str), "%a %d", tm_info);
    
    // Combine into single string with comma after day
    char combined[128];
    snprintf(combined, sizeof(combined), "%s, %s", date_str, time_str);
    
    // Update the time label
    if (center->time_label) {
        gtk_label_set_text(GTK_LABEL(center->time_label), combined);
    }
}

// Update music cycling display
void update_music_cycling(CenterModule* center) {
    if (strcmp(center->current_track, "NOTHING") == 0) {
        strcpy(center->display_track, "NOTHING");
        center->track_offset = 0;
    } else {
        // Use UTF-8 aware string handling for proper display of international characters
        glong utf8_len = g_utf8_strlen(center->current_track, -1);
        
        if (utf8_len <= 25) {
            // Short enough, show it all - no cycling needed
            strncpy(center->display_track, center->current_track, sizeof(center->display_track) - 1);
            center->display_track[sizeof(center->display_track) - 1] = '\0';
            center->track_offset = 0;
        } else {
            // For long tracks, use proper UTF-8 scrolling with wrap-around
            int max_display_chars = 25;
            glong offset_pos = center->track_offset % utf8_len;
            
            // Build display string with wrap-around support
            GString *display = g_string_new("");
            
            for (int i = 0; i < max_display_chars; i++) {
                glong char_pos = (offset_pos + i) % utf8_len;
                gchar *char_ptr = g_utf8_offset_to_pointer(center->current_track, char_pos);
                gunichar uc = g_utf8_get_char(char_ptr);
                g_string_append_unichar(display, uc);
            }
            
            strncpy(center->display_track, display->str, sizeof(center->display_track) - 1);
            center->display_track[sizeof(center->display_track) - 1] = '\0';
            g_string_free(display, TRUE);
            
            // Update offset for next cycle (move by 1 UTF-8 character, not byte)
            center->track_offset = (center->track_offset + 1) % utf8_len;
        }
    }
}

// Update center module display
void update_center_display(CenterModule* center) {
    // Update time and date
    get_time_date_info(center);
    
    // Update music info
    get_music_info(center);
    
    // Update music cycling
    update_music_cycling(center);
    
    // Update music display
    if (center->music_label && center->music_icon) {
        char music_text[512];
        char icon_text[8];
        
        // Update icon only when status changes
        if (strcmp(center->current_status, center->last_status) != 0) {
            if (strcmp(center->current_track, "NOTHING") == 0) {
                snprintf(icon_text, sizeof(icon_text), "");
            } else {
                // Determine play/pause icon
                if (strcmp(center->current_status, "Playing") == 0) {
                    snprintf(icon_text, sizeof(icon_text), "");
                } else if (strcmp(center->current_status, "Paused") == 0) {
                    snprintf(icon_text, sizeof(icon_text), "");
                } else {
                    snprintf(icon_text, sizeof(icon_text), "");
                }
            }
            gtk_label_set_text(GTK_LABEL(center->music_icon), icon_text);
            strcpy(center->last_status, center->current_status);
        }
        
        // Update music text (just the track name, no icon)
        if (strcmp(center->current_track, "NOTHING") == 0) {
            snprintf(music_text, sizeof(music_text), "NOTHING");
        } else {
            snprintf(music_text, sizeof(music_text), "%s", center->display_track);
        }
        
        gtk_label_set_text(GTK_LABEL(center->music_label), music_text);
    }
}

// Function to get the appropriate battery icon based on percentage
const char* get_battery_icon_path(int percentage) {
    static char path[256];
    const char* home = getenv("HOME");
    
    // Select icon based on percentage ranges
    if (percentage >= 0 && percentage <= 19) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-10.png", home);
    } else if (percentage >= 20 && percentage <= 39) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-20.png", home);
    } else if (percentage >= 40 && percentage <= 49) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-40.png", home);
    } else if (percentage >= 50 && percentage <= 59) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-50.png", home);
    } else if (percentage >= 60 && percentage <= 79) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-60.png", home);
    } else if (percentage >= 80 && percentage <= 89) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-80.png", home);
    } else if (percentage >= 90 && percentage <= 99) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-90.png", home);
    } else if (percentage == 100) {
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-100.png", home);
    } else {
        // Fallback for any unexpected values
        snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bat-10.png", home);
    }
    
    return path;
}

// Function to get workspace icon path
const char* get_workspace_icon_path(int workspace_num) {
    static char path[256];
    const char* home = getenv("HOME");
    
    // Check cached variant when theme is light (don't read file every time)
    if (current_theme == THEME_LIGHT && current_variant == 1) {
        // cyrene - use AMPH subfolder
        snprintf(path, sizeof(path), "%s/.config/Elysia/assets/workspace/AMPH/%d.png", home, workspace_num);
    } else {
        // ely (default) or dark theme - use base workspace folder
        snprintf(path, sizeof(path), "%s/.config/Elysia/assets/workspace/%d.png", home, workspace_num);
    }
    
    return path;
}


// Function to get current workspace from Hyprland (HIGHLY OPTIMIZED - minimal blocking)
void get_hyprland_workspaces(WorkspacesModule* workspaces) {
    // Use hyprctl monitors to get active workspace instantly (much faster than separate calls)
    FILE* fp = popen("hyprctl -j monitors 2>/dev/null | jq -r '.[0].activeWorkspace.id' 2>/dev/null", "r");
    if (fp) {
        if (fscanf(fp, "%d", &workspaces->current_workspace) != 1) {
            workspaces->current_workspace = 1;
        }
        pclose(fp);
    } else {
        workspaces->current_workspace = 1;
    }
    
    // Reset workspace list
    workspaces->num_active_workspaces = 0;
    workspaces->in_special_workspace = FALSE;
    
    // Get ALL workspaces (not just those with windows) to fix visibility issue
    fp = popen("hyprctl -j workspaces 2>/dev/null | jq -r '.[] | select(.id >= 1 and .id <= 12) | .id' 2>/dev/null", "r");
    if (fp) {
        int ws_id;
        while (fscanf(fp, "%d", &ws_id) == 1 && workspaces->num_active_workspaces < 16) {
            workspaces->active_workspaces[workspaces->num_active_workspaces] = ws_id;
            workspaces->num_active_workspaces++;
        }
        pclose(fp);
    }
    
    // Always include the current workspace even if it has no windows
    gboolean current_included = FALSE;
    for (int i = 0; i < workspaces->num_active_workspaces; i++) {
        if (workspaces->active_workspaces[i] == workspaces->current_workspace) {
            current_included = TRUE;
            break;
        }
    }
    
    if (!current_included && workspaces->current_workspace >= 1 && workspaces->current_workspace <= 12) {
        workspaces->active_workspaces[workspaces->num_active_workspaces] = workspaces->current_workspace;
        workspaces->num_active_workspaces++;
    }
    
    // Sort workspaces numerically to fix ordering issue
    for (int i = 0; i < workspaces->num_active_workspaces - 1; i++) {
        for (int j = 0; j < workspaces->num_active_workspaces - i - 1; j++) {
            if (workspaces->active_workspaces[j] > workspaces->active_workspaces[j + 1]) {
                int temp = workspaces->active_workspaces[j];
                workspaces->active_workspaces[j] = workspaces->active_workspaces[j + 1];
                workspaces->active_workspaces[j + 1] = temp;
            }
        }
    }
    
    // If no workspaces found at all, show at least workspace 1
    if (workspaces->num_active_workspaces == 0) {
        workspaces->active_workspaces[0] = 1;
        workspaces->num_active_workspaces = 1;
        // DEBUG: No workspaces found, defaulting to workspace 1
    }
}

// Workspace button click handler (ASYNC - non-blocking)
gboolean on_workspace_clicked(GtkWidget* widget, GdkEventButton* event, gpointer data) {
    int workspace_num = GPOINTER_TO_INT(data);
    char command[256];
    
    // Debug output
    g_print("Workspace %d clicked\n", workspace_num);
    
    snprintf(command, sizeof(command), "hyprctl dispatch workspace %d", workspace_num);
    
    // Use async spawn to avoid blocking the UI thread
    GError *error = NULL;
    gboolean success = g_spawn_command_line_async(command, &error);
    
    if (!success) {
        g_print("Failed to execute workspace command: %s\n", error ? error->message : "Unknown error");
        if (error) g_error_free(error);
    } else {
        g_print("Workspace command executed successfully\n");
    }
    
    // Immediately update the current workspace number for visual feedback (optimistic update)
    if (global_workspaces) {
        global_workspaces->current_workspace = workspace_num;
        
        // Update all button styles immediately for instant visual feedback
        for (int i = 0; i < 12; i++) {
            GtkWidget *btn = global_workspaces->workspace_buttons[i];
            if (btn) {
                if (i + 1 == workspace_num) {
                    gtk_widget_set_name(btn, "workspace-button-active");
                } else {
                    gtk_widget_set_name(btn, "workspace-button-inactive");
                }
            }
        }
        
        // Force immediate display update for instant responsiveness (skip hyprland query)
        update_workspace_display_full(global_workspaces, FALSE);
    }
    return TRUE; // Stop event propagation
}

// --------------------- WORKSPACES (REVEALER) FIX w/ delayed collapse ---------------------

// Cancel collapse timeout if pending
void cancel_workspaces_collapse(WorkspacesModule *workspaces) {
    if (workspaces->workspaces_collapse_timeout_id != 0) {
        g_source_remove(workspaces->workspaces_collapse_timeout_id);
        workspaces->workspaces_collapse_timeout_id = 0;
    }
}

// Collapse timeout callback (hides all rows). Returns FALSE to remove the timer.
gboolean workspaces_do_collapse(gpointer data) {
    WorkspacesModule *workspaces = (WorkspacesModule*)data;
    gtk_widget_hide(workspaces->workspaces_second_row);
    gtk_widget_hide(workspaces->workspaces_third_row);
    gtk_widget_hide(workspaces->workspaces_fourth_row);
    workspaces->workspaces_expanded = FALSE;
    workspaces->workspaces_collapse_timeout_id = 0;
    return FALSE;
}


// Optimized update: only change style (active/inactive). No show/hide or heavy ops.
void update_workspace_display(WorkspacesModule* workspaces) {
    update_workspace_display_full(workspaces, TRUE);
}

// Full update with optional hyprland query
void update_workspace_display_full(WorkspacesModule* workspaces, gboolean query_hyprland) {
    static int last_current_workspace = -1;
    static int last_num_active = 0;
    static int last_active_workspaces[16] = {0};
    
    // Only query hyprland if requested (skip for immediate updates)
    if (query_hyprland) {
        get_hyprland_workspaces(workspaces);
    }

    // Check if anything actually changed to avoid unnecessary updates
    gboolean changed = (last_current_workspace != workspaces->current_workspace) ||
                       (last_num_active != workspaces->num_active_workspaces);
    
    if (!changed) {
        // Check if the active workspace list changed
        for (int i = 0; i < workspaces->num_active_workspaces; i++) {
            if (last_active_workspaces[i] != workspaces->active_workspaces[i]) {
                changed = TRUE;
                break;
            }
        }
    }
    
    // If nothing changed, skip the update
    if (!changed) {
        return;
    }
    
    // Update cache
    last_current_workspace = workspaces->current_workspace;
    last_num_active = workspaces->num_active_workspaces;
    memcpy(last_active_workspaces, workspaces->active_workspaces, sizeof(last_active_workspaces));

    // Always show first row buttons (1-3) regardless of apps
    for (int i = 0; i < 3; i++) {
        GtkWidget *btn = workspaces->workspace_buttons[i];
        if (btn) {
            gtk_widget_show(btn);
            
            // Set active/inactive style
            if (i + 1 == workspaces->current_workspace) {
                gtk_widget_set_name(btn, "workspace-button-active");
            } else {
                gtk_widget_set_name(btn, "workspace-button-inactive");
            }
        }
    }

    // Hide buttons for rows 4-12 first
    for (int i = 3; i < 12; i++) {
        GtkWidget *btn = workspaces->workspace_buttons[i];
        if (!btn) continue;
        gtk_widget_hide(btn);
    }

    // Show buttons for active workspaces in rows 4-12 (when not hovering)
    if (!workspaces->workspaces_expanded) {
        for (int i = 0; i < workspaces->num_active_workspaces; i++) {
            int ws_num = workspaces->active_workspaces[i];
            if (ws_num >= 4 && ws_num <= 12) {
                int btn_index = ws_num - 1;
                GtkWidget *btn = workspaces->workspace_buttons[btn_index];
                if (btn) {
                    gtk_widget_show(btn);
                    
                    // Set active/inactive style
                    if (ws_num == workspaces->current_workspace) {
                        gtk_widget_set_name(btn, "workspace-button-active");
                    } else {
                        gtk_widget_set_name(btn, "workspace-button-inactive");
                    }
                }
            }
        }
    }
    
    // Always ensure workspace module is visible (first row is always shown)
    gtk_widget_show(workspaces->workspaces_container);
    gtk_widget_show(workspaces->workspaces_main_box);
}

// Hover enter: show the second row and cancel any pending collapse
gboolean on_workspaces_enter(GtkWidget* widget, GdkEventCrossing* event, gpointer data) {
    WorkspacesModule* workspaces = (WorkspacesModule*)data;
    // Cancel scheduled collapse if any
    cancel_workspaces_collapse(workspaces);

    if (!workspaces->workspaces_expanded) {
        workspaces->workspaces_expanded = TRUE;
        
        // Show ALL workspace buttons on hover (1-12)
        for (int i = 0; i < 12; i++) {
            GtkWidget *btn = workspaces->workspace_buttons[i];
            if (btn) {
                gtk_widget_show(btn);
                
                // Set active/inactive style based on current workspace
                if (i + 1 == workspaces->current_workspace) {
                    gtk_widget_set_name(btn, "workspace-button-active");
                } else {
                    gtk_widget_set_name(btn, "workspace-button-inactive");
                }
            }
        }
        
        // Show all row containers
        gtk_widget_show(workspaces->workspaces_second_row);
        gtk_widget_show(workspaces->workspaces_third_row);
        gtk_widget_show(workspaces->workspaces_fourth_row);
    }
    return FALSE;
}

// Hover leave: schedule the second row to hide after a short delay.
// This prevents quick flicker when moving pointer between first/second rows.
gboolean on_workspaces_leave(GtkWidget* widget, GdkEventCrossing* event, gpointer data) {
    WorkspacesModule* workspaces = (WorkspacesModule*)data;

    // If a collapse is already pending, do nothing
    if (workspaces->workspaces_collapse_timeout_id != 0) {
        return FALSE;
    }

    // Schedule collapse after 300ms (tweak this value if you want faster/slower)
    workspaces->workspaces_collapse_timeout_id = g_timeout_add(300, workspaces_do_collapse, workspaces);
    return FALSE;
}

// Create independent workspaces module window
WorkspacesModule* create_workspaces_module() {
    WorkspacesModule *workspaces = g_malloc0(sizeof(WorkspacesModule));
    
    // Create independent window for workspaces
    workspaces->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(workspaces->window), "Workspaces Module");
    gtk_window_set_default_size(GTK_WINDOW(workspaces->window), scale_size(150), scale_size(50)); // Smaller, just for workspaces
    
    // Make window transparent
    gtk_widget_set_app_paintable(workspaces->window, TRUE);
    GdkScreen *screen = gtk_widget_get_screen(workspaces->window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) {
        gtk_widget_set_visual(workspaces->window, visual);
    }
    
    // Initialize layer shell for workspaces window
    gtk_layer_init_for_window(GTK_WINDOW(workspaces->window));
    gtk_layer_set_layer(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_LAYER_TOP);
    // CRITICAL: Set layer to OVERLAY to be above TOP layer
    
    // Position at the top-right corner
    gtk_layer_set_anchor(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_LEFT, FALSE);

    
    // Don't reserve any exclusive zone space
    gtk_layer_set_exclusive_zone(GTK_WINDOW(workspaces->window), scale_size(-90));
    
    gtk_layer_set_margin(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_LEFT, 0);
    // Position it at the very top with some padding from right edge
    gtk_layer_set_margin(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_TOP, 0); // 10px from top
    gtk_layer_set_margin(GTK_WINDOW(workspaces->window), GTK_LAYER_SHELL_EDGE_RIGHT, scale_size(5)); // 20px from right edge
    
    // Create main workspaces container
    workspaces->workspaces_container = gtk_event_box_new();
    gtk_widget_set_name(workspaces->workspaces_container, "workspaces-container");
    gtk_widget_set_halign(workspaces->workspaces_container, GTK_ALIGN_END);
    gtk_widget_set_valign(workspaces->workspaces_container, GTK_ALIGN_START); // Align to top
    
    // Enable events
    gtk_widget_set_events(workspaces->workspaces_container, 
        GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | 
        GDK_POINTER_MOTION_MASK | GDK_BUTTON_PRESS_MASK);
    gtk_widget_set_can_focus(workspaces->workspaces_container, FALSE);
    gtk_widget_set_sensitive(workspaces->workspaces_container, TRUE);
    
    // Create vertical box to hold first row and additional rows
    GtkWidget* workspaces_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, scale_size(4));
    gtk_container_add(GTK_CONTAINER(workspaces->workspaces_container), workspaces_vbox);
    
    // Main box - this will be the base container that doesn't change size
    workspaces->workspaces_main_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, scale_size(4));
    gtk_widget_set_name(workspaces->workspaces_main_box, "workspaces-main-box");
    gtk_box_pack_start(GTK_BOX(workspaces_vbox), workspaces->workspaces_main_box, FALSE, FALSE, 0);
    
    // First row (1 2 3) - visible always
    GtkWidget* first_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_name(first_row, "workspaces-first-row");
    gtk_box_pack_start(GTK_BOX(workspaces->workspaces_main_box), first_row, FALSE, FALSE, 0);
    
    // Second row (4 5 6) - hidden initially
    GtkWidget* second_row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_name(second_row_box, "workspaces-second-row-box");
    gtk_box_pack_start(GTK_BOX(workspaces->workspaces_main_box), second_row_box, FALSE, FALSE, 0);
    gtk_widget_hide(second_row_box);
    
    // Third row (7 8 9) - hidden initially
    GtkWidget* third_row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_name(third_row_box, "workspaces-third-row-box");
    gtk_box_pack_start(GTK_BOX(workspaces->workspaces_main_box), third_row_box, FALSE, FALSE, 0);
    gtk_widget_hide(third_row_box);
    
    // Fourth row (10 11 12) - hidden initially
    GtkWidget* fourth_row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_name(fourth_row_box, "workspaces-fourth-row-box");
    gtk_box_pack_start(GTK_BOX(workspaces->workspaces_main_box), fourth_row_box, FALSE, FALSE, 0);
    gtk_widget_hide(fourth_row_box);
    
    // Store the row boxes
    workspaces->workspaces_second_row = second_row_box;
    workspaces->workspaces_third_row = third_row_box;
    workspaces->workspaces_fourth_row = fourth_row_box;

    // Initialize collapse timeout id
    workspaces->workspaces_collapse_timeout_id = 0;

    // Create workspace buttons 1..12 once, add first 1..3 to first_row and 4..6 to second_row_box
    for (int i = 0; i < 12; i++) {
        GtkWidget* button = gtk_button_new();
        gtk_widget_set_name(button, "workspace-button-inactive");
        gtk_widget_set_size_request(button, scale_size(60), scale_size(30));
        gtk_widget_set_can_focus(button, FALSE);
        gtk_widget_set_sensitive(button, TRUE);

        // Try to load the icon once
        const char* icon_path = get_workspace_icon_path(i + 1);
        GtkWidget* content = NULL;

        if (access(icon_path, F_OK) == 0) {
            GError* error = NULL;
            GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(60), scale_size(30), TRUE, &error);
            if (pixbuf) {
                GtkWidget* icon = gtk_image_new_from_pixbuf(pixbuf);
                gtk_widget_set_name(icon, "workspace-icon");
                content = icon;
                g_object_unref(pixbuf);
            } else {
                if (error) g_error_free(error);
                char text[8];
                snprintf(text, sizeof(text), "%d", i + 1);
                content = gtk_label_new(text);
                gtk_widget_set_name(content, "workspace-label");
            }
        } else {
            // Fallback text label
            char text[8];
            snprintf(text, sizeof(text), "%d", i + 1);
            content = gtk_label_new(text);
            gtk_widget_set_name(content, "workspace-label");
        }

        gtk_container_add(GTK_CONTAINER(button), content);
        workspaces->workspace_buttons[i] = button;

        // Connect button-press-event handler (more reliable than clicked)
        g_signal_connect(button, "button-press-event", G_CALLBACK(on_workspace_clicked), GINT_TO_POINTER(i + 1));
        
        // Pack ALL buttons into their correct rows permanently
        if (i < 3) {
            // first row (1..3) - pack permanently
            gtk_box_pack_start(GTK_BOX(first_row), button, FALSE, FALSE, 0);
        } else if (i < 6) {
            // second row (4..6) - pack permanently
            gtk_box_pack_start(GTK_BOX(second_row_box), button, FALSE, FALSE, 0);
        } else if (i < 9) {
            // third row (7..9) - pack permanently
            gtk_box_pack_start(GTK_BOX(third_row_box), button, FALSE, FALSE, 0);
        } else if (i < 12) {
            // fourth row (10..12) - pack permanently
            gtk_box_pack_start(GTK_BOX(fourth_row_box), button, FALSE, FALSE, 0);
        }
    }

    // Add workspaces container to the window
    gtk_container_add(GTK_CONTAINER(workspaces->window), workspaces->workspaces_container);

    // Connect hover events to container (enter/leave will toggle the revealer)
    g_signal_connect(workspaces->workspaces_container, "enter-notify-event", G_CALLBACK(on_workspaces_enter), workspaces);
    g_signal_connect(workspaces->workspaces_container, "leave-notify-event", G_CALLBACK(on_workspaces_leave), workspaces);

    // Make sure children also propagate enter/leave so moving into child cancels collapse:
    // connect enter/leave on all row boxes to cancel/schedule collapse too.
    g_signal_connect(second_row_box, "enter-notify-event", G_CALLBACK(on_workspaces_enter), workspaces);
    g_signal_connect(second_row_box, "leave-notify-event", G_CALLBACK(on_workspaces_leave), workspaces);
    g_signal_connect(third_row_box, "enter-notify-event", G_CALLBACK(on_workspaces_enter), workspaces);
    g_signal_connect(third_row_box, "leave-notify-event", G_CALLBACK(on_workspaces_leave), workspaces);
    g_signal_connect(fourth_row_box, "enter-notify-event", G_CALLBACK(on_workspaces_enter), workspaces);
    g_signal_connect(fourth_row_box, "leave-notify-event", G_CALLBACK(on_workspaces_leave), workspaces);

    // Initialize workspace state
    workspaces->workspaces_expanded = FALSE;
    workspaces->current_workspace = 1;
    workspaces->num_active_workspaces = 0;
    
    return workspaces;
}


// --------------------- END WORKSPACES FIX ---------------------

// --------------------- CENTER MODULE ---------------------

// Timer callback for updating center module
gboolean center_update_timer(gpointer data) {
    CenterModule *center = (CenterModule *)data;
    update_center_display(center);
    return TRUE; // Continue timer
}

// Timer callback for music cycling
gboolean music_cycle_timer(gpointer data) {
    CenterModule *center = (CenterModule *)data;
    update_music_cycling(center);
    
    // Update music display with new cycling text
    if (center->music_label && center->music_icon) {
        char music_text[512];
        char icon_text[8];
        
        if (strcmp(center->current_track, "NOTHING") == 0) {
            snprintf(music_text, sizeof(music_text), "NOTHING");
            snprintf(icon_text, sizeof(icon_text), "");
        } else {
            // Determine play/pause icon
            if (strcmp(center->current_status, "Playing") == 0) {
                snprintf(icon_text, sizeof(icon_text), "");
            } else if (strcmp(center->current_status, "Paused") == 0) {
                snprintf(icon_text, sizeof(icon_text), "");
            } else {
                snprintf(icon_text, sizeof(icon_text), "");
            }
            
            // Format: "display_track" (icon is handled separately)
            snprintf(music_text, sizeof(music_text), "%s", center->display_track);
        }
        
        gtk_label_set_text(GTK_LABEL(center->music_label), music_text);
    }
    
    return TRUE; // Continue timer
}

// Create center module
CenterModule* create_center_module() {
    CenterModule *center = g_malloc0(sizeof(CenterModule));
    
    // Create independent window for center module
    center->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(center->window), "Center Module");
    gtk_window_set_default_size(GTK_WINDOW(center->window), scale_size(300), scale_size(50)); // Adjust size as needed
    
    // Make window transparent
    gtk_widget_set_app_paintable(center->window, TRUE);
    GdkScreen *screen = gtk_widget_get_screen(center->window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) {
        gtk_widget_set_visual(center->window, visual);
    }
    
    // Initialize layer shell for center window
    gtk_layer_init_for_window(GTK_WINDOW(center->window));
    gtk_layer_set_layer(GTK_WINDOW(center->window), GTK_LAYER_SHELL_LAYER_TOP);
    
    // Position at the top-center
    gtk_layer_set_anchor(GTK_WINDOW(center->window), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(center->window), GTK_LAYER_SHELL_EDGE_LEFT, FALSE);
    gtk_layer_set_anchor(GTK_WINDOW(center->window), GTK_LAYER_SHELL_EDGE_RIGHT, FALSE);
    
    // Don't reserve any exclusive zone space
    gtk_layer_set_exclusive_zone(GTK_WINDOW(center->window), -1);
    
    // Position it at the top center with some padding
    gtk_layer_set_margin(GTK_WINDOW(center->window), GTK_LAYER_SHELL_EDGE_TOP, scale_size(5)); // 5px from top
    
    // Create center container as a button (like settings button)
    center->center_container = gtk_button_new();
    gtk_widget_set_name(center->center_container, "center-container");
    gtk_widget_set_halign(center->center_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(center->center_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(center->center_container, FALSE);
    gtk_widget_set_sensitive(center->center_container, TRUE);
    
    // Add center container to the window
    gtk_container_add(GTK_CONTAINER(center->window), center->center_container);
    
    // Connect click handlers to center container
    g_signal_connect(center->center_container, "clicked", G_CALLBACK(on_center_clicked_simple), NULL);
    g_signal_connect(center->center_container, "button-press-event", G_CALLBACK(on_center_right_clicked), NULL);
    
    // Create main horizontal box for center content (Date, TIME, MusicTitle)
    GtkWidget* center_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_halign(center_hbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(center_hbox, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(center_hbox, FALSE);
    gtk_container_add(GTK_CONTAINER(center->center_container), center_hbox);
    
    // Create time/date label
    center->time_label = gtk_label_new("Mon 23, 09:52 AM");
    gtk_widget_set_name(center->time_label, "center-time-label");
    gtk_widget_set_halign(center->time_label, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(center_hbox), center->time_label, FALSE, FALSE, 0);
    
    // Create music container
    GtkWidget* music_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(4));
    gtk_widget_set_name(music_container, "music-container");
    gtk_widget_set_halign(music_container, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(center_hbox), music_container, FALSE, FALSE, 0);
    
    // Create music icon label
    center->music_icon = gtk_label_new("");
    gtk_widget_set_name(center->music_icon, "music-icon");
    gtk_box_pack_start(GTK_BOX(music_container), center->music_icon, FALSE, FALSE, 0);
    
    // Create music info label
    center->music_label = gtk_label_new("NOTHING");
    gtk_widget_set_name(center->music_label, "music-label");
    gtk_box_pack_start(GTK_BOX(music_container), center->music_label, FALSE, FALSE, 0);
    
    // Initialize music info
    strcpy(center->current_track, "NOTHING");
    strcpy(center->current_artist, "");
    strcpy(center->current_status, "Stopped");
    strcpy(center->last_status, "Stopped");
    strcpy(center->display_track, "NOTHING");
    center->track_offset = 0;
    
    return center;
}

// Cleanup function for center module
void cleanup_center_module(CenterModule *center) {
    if (!center) return;
    if (center->center_update_timer > 0) {
        g_source_remove(center->center_update_timer);
    }
    if (center->music_cycle_timer > 0) {
        g_source_remove(center->music_cycle_timer);
    }
    g_free(center);
}

// --------------------- END CENTER MODULE ---------------------

// --------------------- TRAY MODULE ---------------------

// Create independent tray module window
TrayModule* create_tray_module() {
    TrayModule *tray = g_malloc0(sizeof(TrayModule));
    
    // Create independent window for tray module
    tray->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(tray->window), "Tray Module");
    gtk_window_set_default_size(GTK_WINDOW(tray->window), scale_size(200), scale_size(50)); // Adjust size as needed
    
    // Make window transparent
    gtk_widget_set_app_paintable(tray->window, TRUE);
    GdkScreen *screen = gtk_widget_get_screen(tray->window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) {
        gtk_widget_set_visual(tray->window, visual);
    }
    
    // Initialize layer shell for tray window
    gtk_layer_init_for_window(GTK_WINDOW(tray->window));
    gtk_layer_set_layer(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_LAYER_TOP);
    
    // Position at the top-right corner
    gtk_layer_set_anchor(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_EDGE_LEFT, FALSE);
    
    // Don't reserve any exclusive zone space
    gtk_layer_set_exclusive_zone(GTK_WINDOW(tray->window), -1);
    
    // Position it at the top right with some padding
    gtk_layer_set_margin(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_EDGE_TOP, scale_size(4)); // 0px from top
    gtk_layer_set_margin(GTK_WINDOW(tray->window), GTK_LAYER_SHELL_EDGE_RIGHT, scale_size(400)); // 5px from right edge
    
    // Create tray container
    tray->tray_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(4));
    gtk_widget_set_name(tray->tray_container, "tray-container");
    gtk_widget_set_halign(tray->tray_container, GTK_ALIGN_END);
    gtk_widget_set_valign(tray->tray_container, GTK_ALIGN_CENTER);
    
    // Add tray container to the window
    gtk_container_add(GTK_CONTAINER(tray->window), tray->tray_container);
    
    // Initialize tray apps system
    if (!tray_apps_init(tray->tray_container)) {
        g_warning("Failed to initialize tray apps system");
    } else {
        g_print("Tray apps system initialized successfully\n");
    }
    
    return tray;
}

// Create independent window module window
WindowModuleWindow* create_window_module_window() {
    WindowModuleWindow *window_win = g_malloc0(sizeof(WindowModuleWindow));
    
    // Create independent window for window module
    window_win->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_win->window), "Window Module");
    gtk_window_set_default_size(GTK_WINDOW(window_win->window), scale_size(200), scale_size(50));
    
    // Make window transparent
    gtk_widget_set_app_paintable(window_win->window, TRUE);
    GdkScreen *screen = gtk_widget_get_screen(window_win->window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) {
        gtk_widget_set_visual(window_win->window, visual);
    }
    
    // Initialize layer shell for window
    gtk_layer_init_for_window(GTK_WINDOW(window_win->window));
    gtk_layer_set_layer(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_LAYER_TOP);
    
    // Position at the top-right corner, to the left of tray
    gtk_layer_set_anchor(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_EDGE_LEFT, FALSE);
    
    // Don't reserve any exclusive zone space
    gtk_layer_set_exclusive_zone(GTK_WINDOW(window_win->window), -1);
    
    // Position it to the left of tray module (tray is at 210px, so window at 420px)
    gtk_layer_set_margin(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_EDGE_TOP, scale_size(7));
    gtk_layer_set_margin(GTK_WINDOW(window_win->window), GTK_LAYER_SHELL_EDGE_RIGHT, scale_size(230));
    
    // Create window container
    window_win->window_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(4));
    gtk_widget_set_name(window_win->window_container, "window-module-container");
    gtk_widget_set_halign(window_win->window_container, GTK_ALIGN_END);
    gtk_widget_set_valign(window_win->window_container, GTK_ALIGN_CENTER);
    
    // Add window container to the window
    gtk_container_add(GTK_CONTAINER(window_win->window), window_win->window_container);
    
    // Create and add the actual window module
    WindowModule *window_module = create_window_module();
    if (window_module) {
        GtkWidget* window_module_container = window_module_get_container(window_module);
        if (window_module_container) {
            gtk_box_pack_start(GTK_BOX(window_win->window_container), window_module_container, FALSE, FALSE, 0);
        }
        
        // Set up timer for the window module (very fast updates)
        g_timeout_add(100, window_update_timer, window_module);
        update_window_display(window_module);
    }
    
    return window_win;
}

// Cleanup function for window module window
void cleanup_window_module_window(WindowModuleWindow* window_win) {
    if (!window_win) return;
    g_free(window_win);
}

// Cleanup function for tray module
void cleanup_tray_module(TrayModule *tray) {
    if (!tray) return;
    
    // Shutdown tray apps system
    if (tray_apps_is_initialized()) {
        tray_apps_shutdown();
    }
    
    g_free(tray);
}

// --------------------- END TRAY MODULE ---------------------

// Update tooltip text for battery components
void update_battery_tooltip(BatteryBar *bar, int percentage) {
    char tooltip_text[128];
    int charging = is_battery_charging();
    int time_left = calculate_time_left();
    
    // Desktop mode: no battery present
    if (!device_has_battery) {
        const char* user = getenv("USER");
        if (!user || strlen(user) == 0) user = "USER";
        snprintf(tooltip_text, sizeof(tooltip_text), "User: %s\nNo battery present", user);
        gtk_widget_set_tooltip_text(bar->battery_icon, tooltip_text);
        gtk_widget_set_tooltip_text(bar->battery_label, tooltip_text);
        gtk_widget_set_tooltip_text(bar->battery_percentage, tooltip_text);
        return;
    }
    
    // Base tooltip text
    if (charging) {
        snprintf(tooltip_text, sizeof(tooltip_text), "Battery: %d%% (Charging)", percentage);
    } else {
        snprintf(tooltip_text, sizeof(tooltip_text), "Battery: %d%%", percentage);
    }
    
    // Add time information
    if (time_left >= 0) {
        int hours = time_left / 60;
        int minutes = time_left % 60;
        
        char time_text[64];
        if (charging) {
            if (time_left == 0) {
                snprintf(time_text, sizeof(time_text), "\nTime left for charge: Full");
            } else if (hours > 0) {
                snprintf(time_text, sizeof(time_text), "\nTime left for charge: %dh %dm", hours, minutes);
            } else {
                snprintf(time_text, sizeof(time_text), "\nTime left for charge: %dm", minutes);
            }
        } else {
            if (hours > 0) {
                snprintf(time_text, sizeof(time_text), "\nTime left to empty: %dh %dm", hours, minutes);
            } else {
                snprintf(time_text, sizeof(time_text), "\nTime left to empty: %dm", minutes);
            }
        }
        
        strncat(tooltip_text, time_text, sizeof(tooltip_text) - strlen(tooltip_text) - 1);
    } else {
        strncat(tooltip_text, "\nTime estimation: Unknown", sizeof(tooltip_text) - strlen(tooltip_text) - 1);
    }
    
    // Set tooltip for battery icon
    gtk_widget_set_tooltip_text(bar->battery_icon, tooltip_text);
    
    // Set tooltip for battery label
    gtk_widget_set_tooltip_text(bar->battery_label, tooltip_text);
    
    // Set tooltip for battery percentage
    gtk_widget_set_tooltip_text(bar->battery_percentage, tooltip_text);
}

// Update battery display
void update_battery_display(BatteryBar *bar) {
    int percentage = get_battery_percentage();
    int charging = is_battery_charging();
    char percentage_text[16];
    char label_text[64];

    if (!device_has_battery) {
        // Desktop mode: show username and 100% icon
        const char* user = getenv("USER");
        if (!user || strlen(user) == 0) {
            user = "USER";
        }
        snprintf(label_text, sizeof(label_text), "%s", user);
        gtk_label_set_text(GTK_LABEL(bar->battery_label), label_text);
        gtk_label_set_text(GTK_LABEL(bar->battery_percentage), "");

        const char* home = getenv("HOME");
        char icon_path[256];
        snprintf(icon_path, sizeof(icon_path), "%s/.icons/ElysiaOS/Other/bat-100.png", home);
        if (access(icon_path, F_OK) == 0) {
            GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(200), scale_size(200), TRUE, NULL);
            if (pixbuf) {
                gtk_image_set_from_pixbuf(GTK_IMAGE(bar->battery_icon), pixbuf);
                g_object_unref(pixbuf);
            }
        }

        // Bars full for aesthetic
        for (int i = 0; i < 8; i++) {
            gtk_widget_set_name(bar->battery_bars[i], "battery-bar-filled");
        }

        // Tooltip will be handled with percentage=100
        update_battery_tooltip(bar, 100);
        bar->current_percentage = 100;
        return;
    }

    // Laptop mode: original behavior
    if (charging) {
        snprintf(label_text, sizeof(label_text), "CHARGING");
        snprintf(percentage_text, sizeof(percentage_text), "%d%%", percentage);
    } else {
        snprintf(label_text, sizeof(label_text), "BATTERY");
        snprintf(percentage_text, sizeof(percentage_text), "%d%%", percentage);
    }
    
    gtk_label_set_text(GTK_LABEL(bar->battery_label), label_text);
    gtk_label_set_text(GTK_LABEL(bar->battery_percentage), percentage_text);
    
    const char* icon_path = get_battery_icon_path(percentage);
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(200), scale_size(200), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(bar->battery_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    int filled_bars = (int)round(percentage / 100.0 * 8.0);
    for (int i = 0; i < 8; i++) {
        if (i < filled_bars - 1 || (i == filled_bars - 1 && i < 5)) {
            gtk_widget_set_name(bar->battery_bars[i], "battery-bar-filled");
        } else {
            gtk_widget_set_name(bar->battery_bars[i], "battery-bar-empty");
        }
    }
    
    update_battery_tooltip(bar, percentage);
    bar->current_percentage = percentage;
}

// Timer callback for updating battery status
gboolean battery_update_timer(gpointer data) {
    BatteryBar *bar = (BatteryBar *)data;
    update_battery_display(bar);
    return TRUE; // Continue timer
}

// Timer callback for updating workspace status
gboolean workspace_update_timer(gpointer data) {
    WorkspacesModule *workspaces = (WorkspacesModule *)data;
    update_workspace_display(workspaces);
    return TRUE; // Continue timer
}

// Click handler for settings button
gboolean on_settings_clicked(GtkWidget *widget, GdkEventButton *event, gpointer data) {
    printf("Settings button clicked!\n");
    // Launch elysettings app
    g_spawn_command_line_async("elysia-widget-daemon --drop-down", NULL);
    return TRUE;
}

// Clicked signal handler
void on_settings_clicked_simple(GtkWidget *widget, gpointer data) {
    printf("Settings button clicked (simple)!\n");
    // Launch elysettings app
    g_spawn_command_line_async("elysia-widget-daemon --drop-down", NULL);
}

// Center module click handler
void on_center_clicked_simple(GtkWidget *widget, gpointer data) {
    printf("Center module clicked!\n");
    // Launch elysia-widget-daemon
    g_spawn_command_line_async("elysia-widget-daemon --show", NULL);
}

// Center module right-click handler for play/pause
gboolean on_center_right_clicked(GtkWidget *widget, GdkEventButton *event, gpointer data) {
    if (event->button == 3) { // Right mouse button
        printf("Center module right-clicked!\n");
        // Toggle play/pause using playerctl
        g_spawn_command_line_async("playerctl play-pause", NULL);
        return TRUE;
    }
    return FALSE;
}

// Function to set input region - temporarily disabled for testing
void set_input_region(BatteryBar *bar) {
    if (!gtk_widget_get_realized(bar->window)) {
        return;
    }
    
    GdkWindow *gdk_window = gtk_widget_get_window(bar->window);
    if (!gdk_window) {
        return;
    }
    
    // Disable input region to allow all clicks to pass through
    gdk_window_input_shape_combine_region(gdk_window, NULL, 0, 0);
}

// Callback for size-allocate to update input region when widget is resized
void on_size_allocate(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
    BatteryBar *bar = (BatteryBar *)data;
    set_input_region(bar);
}

// Detect current GTK theme
ThemeType detect_current_theme() {
    GtkSettings* settings = gtk_settings_get_default();
    if (!settings) return THEME_LIGHT;
    
    gchar* theme_name = NULL;
    g_object_get(settings, "gtk-theme-name", &theme_name, NULL);
    
    ThemeType detected_theme = THEME_LIGHT; // Default to light
    
    if (theme_name) {
        if (g_str_has_prefix(theme_name, "ElysiaOS-HoC")) {
            detected_theme = THEME_DARK;
        } else if (g_str_has_prefix(theme_name, "ElysiaOS")) {
            detected_theme = THEME_LIGHT;
        }
        g_free(theme_name);
    }
    
    return detected_theme;
}

// Read Light.txt and detect variant (ely or cyrene)
// Returns: 0 = ely, 1 = cyrene, -1 = not found or error
int detect_light_variant() {
    const char* home = getenv("HOME");
    if (!home) return -1;
    
    char light_file_path[512];
    snprintf(light_file_path, sizeof(light_file_path), "%s/.config/hypr/Light.txt", home);
    
    FILE* fp = fopen(light_file_path, "r");
    if (!fp) return -1;
    
    char line[256];
    int variant = -1;
    
    while (fgets(line, sizeof(line), fp)) {
        // Remove newline if present
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\n') {
            line[len - 1] = '\0';
        }
        
        // Check for "cyrene" (check first to avoid matching "ely" in "cyrene")
        if (strstr(line, "cyrene") != NULL) {
            variant = 1; // cyrene
            break;
        }
        
        // Check for "ely"
        if (strstr(line, "ely") != NULL) {
            variant = 0; // ely
            break;
        }
    }
    
    fclose(fp);
    return variant;
}

// Update power menu icon based on current theme
void update_power_menu_icon(BatteryBar *bar) {
    if (!bar || !bar->settings_icon) return;
    
    const char* home = getenv("HOME");
    char power_path[256];
    const char* icon_name;
    
    if (current_theme == THEME_DARK) {
        icon_name = "hoc-power.png";
    } else {
        // For light theme, use cached variant (don't read file every time)
        if (current_variant == 1) {
            // cyrene
            icon_name = "cyrene-power.png";
        } else {
            // ely (default)
            icon_name = "ely-power.png";
        }
    }
    
    snprintf(power_path, sizeof(power_path), "%s/.icons/ElysiaOS/Other/%s", home, icon_name);
    
    if (access(power_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(power_path, scale_size(40), scale_size(40), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(bar->settings_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
}

// Update workspace icons when theme/variant changes
void update_workspace_icons(WorkspacesModule* workspaces) {
    if (!workspaces) return;
    
    for (int i = 0; i < 12; i++) {
        GtkWidget* button = workspaces->workspace_buttons[i];
        if (!button) continue;
        
        // Get the current content widget from the button
        GList* children = gtk_container_get_children(GTK_CONTAINER(button));
        GtkWidget* old_content = NULL;
        if (children) {
            old_content = GTK_WIDGET(children->data);
            g_list_free(children);
        }
        
        // Get new icon path based on current theme/variant
        const char* icon_path = get_workspace_icon_path(i + 1);
        
        // Try to update existing image widget if it exists and is a GtkImage
        if (old_content && GTK_IS_IMAGE(old_content)) {
            // Existing content is an image, try to update it
            if (access(icon_path, F_OK) == 0) {
                GError* error = NULL;
                GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(60), scale_size(30), TRUE, &error);
                if (pixbuf) {
                    gtk_image_set_from_pixbuf(GTK_IMAGE(old_content), pixbuf);
                    g_object_unref(pixbuf);
                    continue; // Successfully updated, move to next button
                } else {
                    if (error) g_error_free(error);
                }
            }
            // If we get here, icon file doesn't exist or failed to load, need to replace with label
            gtk_container_remove(GTK_CONTAINER(button), old_content);
            char text[8];
            snprintf(text, sizeof(text), "%d", i + 1);
            GtkWidget* new_label = gtk_label_new(text);
            gtk_widget_set_name(new_label, "workspace-label");
            gtk_container_add(GTK_CONTAINER(button), new_label);
            gtk_widget_show(new_label);
        } else {
            // Need to replace content (either label or no content)
            GtkWidget* new_content = NULL;
            
            if (access(icon_path, F_OK) == 0) {
                GError* error = NULL;
                GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(60), scale_size(30), TRUE, &error);
                if (pixbuf) {
                    GtkWidget* icon = gtk_image_new_from_pixbuf(pixbuf);
                    gtk_widget_set_name(icon, "workspace-icon");
                    new_content = icon;
                    g_object_unref(pixbuf);
                } else {
                    if (error) g_error_free(error);
                    char text[8];
                    snprintf(text, sizeof(text), "%d", i + 1);
                    new_content = gtk_label_new(text);
                    gtk_widget_set_name(new_content, "workspace-label");
                }
            } else {
                // Fallback text label
                char text[8];
                snprintf(text, sizeof(text), "%d", i + 1);
                new_content = gtk_label_new(text);
                gtk_widget_set_name(new_content, "workspace-label");
            }
            
            // Remove old content if it exists
            if (old_content) {
                gtk_container_remove(GTK_CONTAINER(button), old_content);
            }
            
            // Add new content and show it
            gtk_container_add(GTK_CONTAINER(button), new_content);
            gtk_widget_show(new_content);
        }
    }
}

// Timer callback to check for theme changes
gboolean theme_check_timer_callback(gpointer data) {
    ThemeType new_theme = detect_current_theme();
    int new_variant = -1;
    
    // Check variant only if theme is light
    if (new_theme == THEME_LIGHT) {
        new_variant = detect_light_variant();
        // If detection fails, default to ely (0)
        if (new_variant == -1) {
            new_variant = 0;
        }
    } else {
        // Reset variant for dark theme
        new_variant = -1;
    }
    
    gboolean theme_changed = (new_theme != current_theme);
    gboolean variant_changed = (new_theme == THEME_LIGHT && new_variant != current_variant);
    
    if (theme_changed || variant_changed) {
        current_theme = new_theme;
        current_variant = new_variant; // Update cached variant
        
        g_print("Theme changed to: %s", (current_theme == THEME_DARK) ? "Dark" : "Light");
        if (new_theme == THEME_LIGHT) {
            if (new_variant == 1) {
                g_print(" (cyrene)");
            } else {
                g_print(" (ely)");
            }
        }
        g_print("\n");
        
        apply_css(); // Reapply CSS with new theme
        
        // Update power menu icon if BatteryBar is available
        if (data) {
            BatteryBar *bar = (BatteryBar *)data;
            update_power_menu_icon(bar);
            
            // Update workspace icons if workspaces module is available
            if (global_workspaces) {
                update_workspace_icons(global_workspaces);
            }
        }
    }
    
    return TRUE; // Continue timer
}

// Apply CSS styling
void apply_css() {
    GtkCssProvider *provider = gtk_css_provider_new();
    GdkDisplay *display = gdk_display_get_default();
    GdkScreen *screen = gdk_display_get_default_screen(display);
    
    // Define theme-specific colors
    const char* hover_color = (current_theme == THEME_DARK) ? "rgba(177, 201, 236, 0.8)" : "rgba(254, 208, 244, 0.8)";
    const char* hover_color_secondary = (current_theme == THEME_DARK) ? "rgba(112, 119, 189, 0.8)" : "rgba(254, 208, 244, 0.6)";
    
    // Scaled sizes for responsive design
    int font_size_15 = scale_size(15);
    int font_size_13 = scale_size(13);
    int font_size_12 = scale_size(12);
    int font_size_11 = scale_size(11);
    int font_size_19 = scale_size(19);
    int border_radius_64 = scale_size(64);
    int border_radius_46 = scale_size(46);
    int border_radius_36 = scale_size(36);
    int border_radius_22 = scale_size(22);
    int border_radius_21 = scale_size(21);
    int border_radius_20 = scale_size(20);
    int border_radius_31 = scale_size(31);
    int border_radius_16 = scale_size(16);
    int border_radius_4 = scale_size(4);
    int padding_10 = scale_size(10);
    int padding_8 = scale_size(8);
    int padding_4 = scale_size(4);
    int padding_2 = scale_size(2);
    int margin_30 = scale_size(30);
    int margin_20 = scale_size(20);
    int margin_13 = scale_size(13);
    int margin_12 = scale_size(12);
    int margin_10 = scale_size(10);
    int margin_8 = scale_size(8);
    int margin_4 = scale_size(4);
    int margin_1 = scale_size(1);
    int shadow_4_8 = scale_size(4);
    int shadow_8_8 = scale_size(8);
    int shadow_2_4 = scale_size(2);
    int shadow_1_2 = scale_size(1);
    int shadow_2_2_4 = scale_size(2);
    
    // Build CSS string with theme-specific colors and scaled sizes
    gchar *css = g_strdup_printf( 
        "window {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#main-box {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    border-radius: %dpx;"
        "}"
        "#settings-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    border: none;"
        "    box-shadow: none;"
        "    margin-left: %dpx;"
        "    margin-bottom: %dpx;"
        "    border-radius: %dpx;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#settings-icon:hover {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
        "    border-radius: %dpx;"
        "    transform: scale(1.05);"
        "}"
        "#settings-icon:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
        "    border-radius: %dpx;"
        "    transform: scale(0.98);"
        "}"
        "#battery-container {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    border-radius: %dpx;"
        "}"
        "#overlay-box {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#text-box {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    padding: -10px 0 0 0;"
        "    margin-top: %dpx;"
        "}"
        "#battery-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: %dpx;"
        "    font-weight: bold;"
        "    text-shadow: %dpx %dpx %dpx rgba(0, 0, 0, 0.8);"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-top: %dpx;"
        "}"
        "#battery-percentage {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: %dpx;"
        "    font-weight: normal;"
        "    text-shadow: %dpx %dpx %dpx rgba(0, 0, 0, 0.8);"
        "    margin-left: 0px;"
        "    padding: 0;"
        "}"
        "#battery-bars-box {"
        "    background-color: transparent;"
        "    margin-left: %dpx;"
        "}"
        ".battery-bar {"
        "    min-width: %dpx;"
        "    min-height: %dpx;"
        "    margin: 0 %dpx;"
        "    border-radius: %dpx;"
        "}"
        "#battery-bar-filled {"
        "    background-color: #00BFFF;"
        "    background-image: linear-gradient(to right, #0099CC, #00CCFF);"
        "}"
        "#battery-bar-empty {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    border: 1px solid rgba(255, 255, 255, 0.5);"
        "}"
        "#workspaces-container {"
        "    background-color: transparent;"
        "    border-radius: %dpx;"
        "    padding: 0;"
        "    margin: 0;"
        "}"
        "#workspaces-main-box {"
        "    background-color: %s;"
        "    border-radius: %dpx;"
        "    padding: %dpx %dpx;"
        "    margin-bottom: %dpx;"
         "    animation-name: blinks;"
         "    animation-duration: 0.3s;"
         "    animation-timing-function: steps(12);"
         "    animation-iteration-count: infinite;"
        "    backdrop-filter: blur(%dpx);"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "}"
        "#workspaces-main-box:hover {"
        "    background-color: rgba(0, 0, 0, 0.7);"
        "    border: %dpx solid rgba(255, 255, 255, 0.5);"
        "}"
        "#workspaces-first-row {"
        "    background-color: transparent;"
        "    border: none;"
        "    padding: 0;"
        "    margin: 0;"
        "}"
        "#workspaces-second-row-box, #workspaces-third-row-box, #workspaces-fourth-row-box {"
        "    background-color: transparent;"
        "    border: none;"
        "    padding: 0;"
        "    margin: 0;"
        "}"
         "#workspace-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "}"
         "#workspace-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    animation-name: blinks;"
         "    animation-duration: 0.3s;"
         "    animation-timing-function: steps(12);"
         "    animation-iteration-count: infinite;"
         "    animation-direction: alternate;"
         "}"
        "#workspace-button-active {"
        "    animation-name: workspace-blink;"
        "    animation-duration: 2s;"
        "    animation-timing-function: steps(12);"
        "    animation-iteration-count: infinite;"
        "    animation-direction: alternate;"
        "    background-color: %s;"
        "    border-radius: %dpx;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.3), inset 0 %dpx %dpx rgba(255, 255, 255, 0.5);"
        "    transition: all 0.2s cubic-bezier(0.4, 0, 0.2, 1);"
        "}"
        "#workspace-button-active:hover {"
        "    background-color: %s;"
        "    background-image: linear-gradient(to bottom, rgba(255, 255, 255, 0.6), %s);"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.4), inset 0 %dpx %dpx rgba(255, 255, 255, 0.6);"
        "    transform: scale(1.05);"
        "    border-radius: %dpx;"
        "}"
        "#workspace-button-inactive {"
        "    border-radius: %dpx;"
        "    background-color: transparent;"
        "    border: none;"
        "}"
        "#workspace-button-inactive:hover {"
        "    border-radius: %dpx;"
        "    background-color: %s;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.3);"
        "    transform: scale(1.03);"
        "}"
        "#workspace-button-active:active, #workspace-button-inactive:active {"
        "    border-radius: %dpx;"
        "    transform: scale(0.98);"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.4), inset 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
        "}"
         "@keyframes workspace-blink {"
         "    to {"
         "        background-color: %s;"
         "        color: white;"
         "    }"
         "}"
         "@keyframes center-blink {"
         "    to {"
         "        background-color: %s;"
         "        color: white;"
         "    }"
         "}"
         "#center-container {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    border: none;"
         "    box-shadow: none;"
         "    border-radius: %dpx;"
         "    padding: %dpx %dpx;"
         "    margin: 0 %dpx;"
         "    margin-bottom: %dpx;"
         "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
         "    transform: scale(1);"
         "}"
         "#center-container:hover {"
        "    animation-name: center-blink;"
        "    animation-duration: 1s;"
        "    animation-timing-function: steps(12);"
        "    animation-iteration-count: infinite;"
        "    animation-direction: alternate;"
         "    background-color: %s;"
         "    background: %s;"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
         "    border-radius: %dpx;"
         "    transform: scale(1.05);"
         "}"
         "#center-time-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'Noto Sans CJK JP', 'Noto Sans CJK SC', 'Noto Sans CJK KR', 'DejaVu Sans', 'Liberation Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "}"
         "#music-container {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    margin: 0;"
         "    padding: 0;"
         "}"
         "#music-icon {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'Noto Sans CJK JP', 'Noto Sans CJK SC', 'Noto Sans CJK KR', 'DejaVu Sans', 'Liberation Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "}"
         "#music-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'Noto Sans CJK JP', 'Noto Sans CJK SC', 'Noto Sans CJK TC', 'Noto Sans CJK KR', 'Noto Sans CJK HK', 'Source Han Sans JP', 'Source Han Sans SC', 'Source Han Sans TC', 'Source Han Sans KR', 'Source Han Sans HK', 'Hiragino Sans', 'Yu Gothic UI', 'Meiryo UI', 'MS UI Gothic', 'WenQuanYi Micro Hei', 'WenQuanYi Zen Hei', 'Droid Sans Fallback', 'DejaVu Sans', 'Liberation Sans', 'Unifont', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: normal;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    white-space: nowrap;"
         "    overflow: hidden;"
         "    text-overflow: ellipsis;"
         "    max-width: %dpx;"
         "}"
         "#tray-container {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    border-radius: %dpx;"
         "    padding: %dpx %dpx;"
         "    margin-right: %dpx;"
         "}"
         "#tray-icon-button {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    border: none;"
         "    box-shadow: none;"
         "    border-radius: %dpx;"
         "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
         "    transform: scale(1);"
         "}"
         "#tray-icon-button:hover {"
         "    background-color: %s;"
         "    background: %s;"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
         "    border-radius: %dpx;"
         "    transform: scale(1.05);"
         "}"
         "#tray-icon-button:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
         "#wifi-container {"
         "    background-color: %s;"
         "    background: %s;"
         "    border: none;"
         "    box-shadow: none;"
         "    border-radius: %dpx;"
         "    padding: %dpx %dpx;"
         "    margin-left: 0px;"
         "    margin-right: 0px;"
         "    margin-bottom: %dpx;"
         "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
         "    transform: scale(1);"
         "}"
         "#wifi-container:hover {"
         "    background-color: %s;"
         "    background: %s;"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
         "    border-radius: %dpx;"
         "    transform: scale(1.05);"
         "}"
         "#wifi-container:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
         "#wifi-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "}"
         "#wifi-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    margin-left: %dpx;"
         "}"
        "#temp-container {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: %dpx;"
        "    padding: %dpx %dpx;"
        "    margin-left: %dpx;"
        "    margin-right: 0px;"
        "    margin-bottom: %dpx;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#temp-container:hover {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
        "    border-radius: %dpx;"
        "    transform: scale(1.05);"
        "}"
         "#temp-container:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
         "#temp-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "}"
         "#temp-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    margin-left: %dpx;"
         "}"
        "#volume-container {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: %dpx;"
        "    padding: %dpx %dpx;"
        "    margin-left: %dpx;"
        "    margin-right: 0px;"
        "    margin-bottom: %dpx;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#volume-container:hover {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
        "    border-radius: %dpx;"
        "    transform: scale(1.05);"
        "}"
         "#volume-container:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
         "#volume-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "}"
         "#volume-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    margin-left: %dpx;"
         "}"
        "#brightness-container {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: %dpx;"
        "    padding: %dpx %dpx;"
        "    margin-left: %dpx;"
        "    margin-right: 0px;"
        "    margin-bottom: %dpx;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#brightness-container:hover {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
        "    border-radius: %dpx;"
        "    transform: scale(1.05);"
        "}"
         "#brightness-container:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
         "#brightness-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "}"
         "#brightness-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    margin-left: %dpx;"
         "}"
         "#window-container {"
         "    background-color: transparent;"
         "    background: transparent;"
         "    border: none;"
         "    box-shadow: none;"
         "    border-radius: %dpx;"
         "    padding: %dpx %dpx;"
         "    margin-left: 0px;"
         "    margin-right: 0px;"
         "    margin-bottom: %dpx;"
         "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
         "    transform: scale(1);"
         "}"
         "#window-container:hover {"
         "    background-color: %s;"
         "    background: %s;"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
         "    border-radius: %dpx;"
         "    transform: scale(1.05);"
         "}"
         "#window-container:active {"
         "    background-color: rgba(255, 255, 255, 0.3);"
         "    background: rgba(255, 255, 255, 0.3);"
         "    border: none;"
         "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
         "    border-radius: %dpx;"
         "    transform: scale(0.98);"
         "}"
        "#bluetooth-container {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: %dpx;"
        "    padding: %dpx %dpx;"
        "    margin-left: %dpx;"
        "    margin-right: 0px;"
        "    margin-bottom: %dpx;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#bluetooth-container:hover {"
        "    background-color: %s;"
        "    background: %s;"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.1);"
        "    border-radius: %dpx;"
        "    transform: scale(1.05);"
        "}"
        "#bluetooth-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 %dpx %dpx rgba(0, 0, 0, 0.2);"
        "    border-radius: %dpx;"
        "    transform: scale(0.98);"
        "}"
        "#bluetooth-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#bluetooth-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: %dpx;"
        "    font-weight: bold;"
        "    text-shadow: %dpx %dpx %dpx #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: %dpx;"
        "}"
         "#window-icon {"
         "    background-color: transparent;"
         "    background: transparent;"
         "}"
         "#window-label {"
         "    color: #ffffff;"
         "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
         "    font-size: %dpx;"
         "    font-weight: bold;"
         "    text-shadow: %dpx %dpx %dpx #fd84cb;"
         "    margin: 0;"
         "    padding: 0;"
         "    margin-left: %dpx;"
         "    max-width: %dpx;"
         "    white-space: nowrap;"
         "    overflow: hidden;"
         "    text-overflow: ellipsis;"
         "}",
         // Format arguments for all the %s and %d placeholders
         border_radius_64, // main-box
         margin_1, margin_12, border_radius_20, // settings-icon
         hover_color, hover_color, // settings-icon:hover colors
         shadow_4_8, shadow_8_8, border_radius_31, // settings-icon:hover sizes
         shadow_2_4, shadow_2_4, border_radius_31, // settings-icon:active
         border_radius_46, // battery-container
         margin_1, // text-box margin-top
         font_size_15, shadow_2_2_4, shadow_2_2_4, scale_size(4), margin_1, // battery-label
         font_size_13, shadow_2_2_4, shadow_2_2_4, scale_size(4), // battery-percentage
         margin_30, // battery-bars-box
         scale_size(60), scale_size(30), margin_4, border_radius_4, // battery-bar
         border_radius_46, // workspaces-container
         (current_theme == THEME_DARK) ? "rgba(177, 201, 236, 0.2)" : "rgba(254, 208, 244, 0.2)", // workspaces-main-box color
         border_radius_36, padding_2, padding_10, margin_10, padding_10, // workspaces-main-box sizes + blur
         padding_2, // workspaces-main-box:hover border
         font_size_12, // workspace-label
         hover_color, // workspace-button-active color
         border_radius_22, shadow_2_4, margin_4, margin_1, shadow_2_4, // workspace-button-active sizes
         hover_color, hover_color, // workspace-button-active:hover colors
         shadow_4_8, shadow_8_8, margin_1, shadow_2_4, border_radius_22, // workspace-button-active:hover sizes
         border_radius_22, // workspace-button-inactive
         border_radius_22, // workspace-button-inactive:hover radius
         (current_theme == THEME_DARK) ? "rgba(177, 201, 236, 0.8)" : "rgba(253, 132, 203, 0.8)", // workspace-button-inactive:hover color
         shadow_2_4, margin_4, // workspace-button-inactive:hover sizes
         border_radius_22, margin_1, shadow_2_4, margin_1, shadow_2_4, // workspace-button-active/inactive:active
         (current_theme == THEME_DARK) ? "#b1c9ec" : "#fd84cb", // workspace-blink animation
         (current_theme == THEME_DARK) ? "rgba(177, 201, 236, 1)" : "rgba(254, 208, 244, 1)", // center-blink animation
         border_radius_21, padding_8, scale_size(16), margin_20, margin_13, // center-container
         hover_color_secondary, hover_color_secondary, // center-container:hover colors
         shadow_4_8, shadow_8_8, border_radius_21, // center-container:hover sizes
         font_size_12, margin_1, margin_1, shadow_2_4, // center-time-label
         font_size_19, margin_1, margin_1, shadow_2_4, // music-icon
         font_size_12, margin_1, margin_1, shadow_2_4, scale_size(200), // music-label
         border_radius_20, padding_4, padding_8, margin_10, // tray-container
         border_radius_16, // tray-icon-button
         hover_color_secondary, hover_color_secondary, // tray-icon-button:hover colors
         shadow_2_4, margin_4, border_radius_16, // tray-icon-button:hover sizes
         margin_1, shadow_2_4, border_radius_16, // tray-icon-button:active
         // WiFi container colors and sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#fed0f4", // wifi-container normal fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // wifi-container gradient
        border_radius_20, padding_4, padding_8, margin_13, // wifi-container sizes
        (current_theme == THEME_DARK) ? "#7077bd" : "#fd84cb", // wifi-container hover fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // wifi-container hover gradient
        shadow_4_8, shadow_8_8, border_radius_21, // wifi-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // wifi-container:active sizes
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, // wifi-label
        // Temp container colors and sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#fed0f4", // temp-container normal fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // temp-container gradient
        border_radius_20, padding_4, padding_8, margin_10, margin_13, // temp-container sizes
        (current_theme == THEME_DARK) ? "#7077bd" : "#fd84cb", // temp-container hover fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // temp-container hover gradient
        shadow_4_8, shadow_8_8, border_radius_21, // temp-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // temp-container:active sizes
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, // temp-label
        // Volume container colors and sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#fed0f4", // volume-container normal fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // volume-container gradient
        border_radius_20, padding_4, padding_8, margin_10, margin_13, // volume-container sizes
        (current_theme == THEME_DARK) ? "#7077bd" : "#fd84cb", // volume-container hover fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // volume-container hover gradient
        shadow_4_8, shadow_8_8, border_radius_21, // volume-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // volume-container:active sizes
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, // volume-label
        // Brightness container colors and sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#fed0f4", // brightness-container normal fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // brightness-container gradient
        border_radius_20, padding_4, padding_8, margin_10, margin_13, // brightness-container sizes
        (current_theme == THEME_DARK) ? "#7077bd" : "#fd84cb", // brightness-container hover fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // brightness-container hover gradient
        shadow_4_8, shadow_8_8, border_radius_21, // brightness-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // brightness-container:active sizes
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, // brightness-label
        // Window container colors and sizes (only hover state, normal is transparent)
        border_radius_20, padding_4, padding_8, margin_13, // window-container sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#ffe0f9", // window-container hover
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#ffe0f9", // window-container hover
        shadow_4_8, shadow_8_8, border_radius_21, // window-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // window-container:active sizes
        // Bluetooth container colors and sizes
        (current_theme == THEME_DARK) ? "#b1c9ec" : "#fed0f4", // bluetooth-container normal fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // bluetooth-container gradient
        border_radius_20, padding_4, padding_8, margin_10, margin_13, // bluetooth-container sizes
        (current_theme == THEME_DARK) ? "#7077bd" : "#fd84cb", // bluetooth-container hover fallback
        (current_theme == THEME_DARK) ? "linear-gradient(62deg, #7077bd 20%, #b1c9ec 70%)" : "linear-gradient(62deg, #fd84cb 20%, #fed0f4 70%)", // bluetooth-container hover gradient
        shadow_4_8, shadow_8_8, border_radius_21, // bluetooth-container:hover sizes
        shadow_2_4, margin_4, border_radius_20, // bluetooth-container:active sizes
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, // bluetooth-label
        font_size_11, margin_1, margin_1, shadow_2_4, margin_4, scale_size(150) // window-label
    );
    
    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(screen,
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    
    g_object_unref(provider);
    g_free(css);
}

// Create the battery bar window
BatteryBar* create_battery_bar() {
    BatteryBar *bar = g_malloc0(sizeof(BatteryBar));
    
    // Create main window
    bar->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(bar->window), "Battery Bar");
    gtk_window_set_default_size(GTK_WINDOW(bar->window), -1, scale_size(140));
    
    // Make window transparent
    gtk_widget_set_app_paintable(bar->window, TRUE);
    GdkScreen *screen = gtk_widget_get_screen(bar->window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) {
        gtk_widget_set_visual(bar->window, visual);
    }
    
    // Initialize layer shell
    gtk_layer_init_for_window(GTK_WINDOW(bar->window));
    gtk_layer_set_layer(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(bar->window), scale_size(30));
    gtk_layer_set_margin(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_TOP, 0);
    gtk_layer_set_margin(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_LEFT, 0);
    gtk_layer_set_margin(GTK_WINDOW(bar->window), GTK_LAYER_SHELL_EDGE_RIGHT, 0);
    
    // Create main horizontal box
    bar->main_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(bar->main_box, "main-box");
    gtk_container_add(GTK_CONTAINER(bar->window), bar->main_box);
    
    // Create settings button (clickable)
    GtkWidget *settings_button = gtk_button_new();
    gtk_widget_set_name(settings_button, "settings-icon");
    gtk_widget_set_size_request(settings_button, scale_size(40), scale_size(40));
    gtk_widget_set_halign(settings_button, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(settings_button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(settings_button, "ElysiaOS PowerMenu");
    gtk_widget_set_sensitive(settings_button, TRUE);
    gtk_widget_set_can_focus(settings_button, FALSE);
    
    // Create image for the button
    bar->settings_icon = gtk_image_new();
    
    // Load power menu icon based on theme (using update function for consistency)
    update_power_menu_icon(bar);
    
    // Add image to button
    gtk_container_add(GTK_CONTAINER(settings_button), bar->settings_icon);
    
    // Connect click handler to button
    g_signal_connect(settings_button, "clicked", G_CALLBACK(on_settings_clicked_simple), NULL);
    g_signal_connect(settings_button, "button-press-event", G_CALLBACK(on_settings_clicked), NULL);
    
    // Create left container for settings and battery
    GtkWidget *left_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(left_container, "left-container");
    gtk_widget_set_halign(left_container, GTK_ALIGN_START);
    gtk_widget_set_hexpand(left_container, FALSE);
    gtk_box_pack_start(GTK_BOX(bar->main_box), left_container, FALSE, FALSE, 0);
    
    // Add settings button to left container
    gtk_box_pack_start(GTK_BOX(left_container), settings_button, FALSE, FALSE, 0);
    
    // Create battery container (aligned to left)
    bar->battery_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(bar->battery_container, "battery-container");
    gtk_widget_set_halign(bar->battery_container, GTK_ALIGN_START);
    gtk_widget_set_valign(bar->battery_container, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(left_container), bar->battery_container, FALSE, FALSE, 0);
    
    // Create overlay to put text on top of icon
    bar->overlay = gtk_overlay_new();
    gtk_widget_set_name(bar->overlay, "overlay-box");
    gtk_box_pack_start(GTK_BOX(bar->battery_container), bar->overlay, FALSE, FALSE, 0);
    
    // Add battery icon as base layer
    bar->battery_icon = gtk_image_new();
    gtk_widget_set_size_request(bar->battery_icon, scale_size(50), scale_size(50));
    gtk_container_add(GTK_CONTAINER(bar->overlay), bar->battery_icon);
    
    // Create text box to overlay on icon
    bar->text_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(10));
    gtk_widget_set_name(bar->text_box, "text-box");
    gtk_widget_set_halign(bar->text_box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(bar->text_box, GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(bar->overlay), bar->text_box);
    
    // Add "BATTERY" label on top of icon
    bar->battery_label = gtk_label_new("BATTERY");
    gtk_widget_set_name(bar->battery_label, "battery-label");
    gtk_box_pack_start(GTK_BOX(bar->text_box), bar->battery_label, FALSE, FALSE, 0);
    
    // Add percentage label next to BATTERY text
    bar->battery_percentage = gtk_label_new("60%");
    gtk_widget_set_name(bar->battery_percentage, "battery-percentage");
    gtk_box_pack_start(GTK_BOX(bar->text_box), bar->battery_percentage, FALSE, FALSE, 0);
    
    // Create battery bars visualization next to the icon
    bar->battery_bars_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(bar->battery_bars_box, "battery-bars-box");
    gtk_widget_set_valign(bar->battery_bars_box, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(bar->battery_container), bar->battery_bars_box, FALSE, FALSE, 0);
    
    // Create 8 battery bar segments
    for (int i = 0; i < 8; i++) {
        bar->battery_bars[i] = gtk_drawing_area_new();
        gtk_widget_set_size_request(bar->battery_bars[i], 0, scale_size(20));
        gtk_style_context_add_class(gtk_widget_get_style_context(bar->battery_bars[i]), "battery-bar");
        gtk_box_pack_start(GTK_BOX(bar->battery_bars_box), bar->battery_bars[i], FALSE, FALSE, 0);
    }
    
    // Create and add WiFi module
    bar->wifi_module = create_wifi_module();
    if (bar->wifi_module) {
        GtkWidget* wifi_container = wifi_module_get_container(bar->wifi_module);
        if (wifi_container) {
            gtk_box_pack_start(GTK_BOX(left_container), wifi_container, FALSE, FALSE, 0);
        }
    }
    
    // Create and add Temperature module
    bar->temp_module = create_temp_module();
    if (bar->temp_module) {
        GtkWidget* temp_container = temp_module_get_container(bar->temp_module);
        if (temp_container) {
            gtk_box_pack_start(GTK_BOX(left_container), temp_container, FALSE, FALSE, 0);
        }
    }
    
    // Create and add Volume module
    bar->volume_module = create_volume_module();
    if (bar->volume_module) {
        GtkWidget* volume_container = volume_module_get_container(bar->volume_module);
        if (volume_container) {
            gtk_box_pack_start(GTK_BOX(left_container), volume_container, FALSE, FALSE, 0);
        }
    }
    
    // Create and add Brightness module
    bar->brightness_module = create_brightness_module();
    if (bar->brightness_module) {
        GtkWidget* brightness_container = brightness_module_get_container(bar->brightness_module);
        if (brightness_container) {
            gtk_box_pack_start(GTK_BOX(left_container), brightness_container, FALSE, FALSE, 0);
        }
    }
    
    // Create and add Bluetooth module
    bar->bluetooth_module = create_bluetooth_module();
    if (bar->bluetooth_module) {
        GtkWidget* bluetooth_container = bluetooth_module_get_container(bar->bluetooth_module);
        if (bluetooth_container) {
            gtk_box_pack_start(GTK_BOX(left_container), bluetooth_container, FALSE, FALSE, 0);
        }
        update_bluetooth_display(bar->bluetooth_module);
        
    }
    
    // Center module is now created separately as its own window
    bar->center_module = create_center_module();
    
    // Connect size-allocate signal to update input region
    g_signal_connect(bar->window, "size-allocate", G_CALLBACK(on_size_allocate), bar);
    
    // Initial battery display update
    update_battery_display(bar);
    
    // Set up timer to update battery every 2 seconds (much faster like Waybar)
    bar->update_timer = g_timeout_add_seconds(2, battery_update_timer, bar);
    
    // Set up timer to update center module every 0.5 seconds (faster music detection)
    bar->center_module->center_update_timer = g_timeout_add_seconds(1, center_update_timer, bar->center_module);
    
    // Set up timer for music cycling every 0.8 seconds (reduced frequency for better performance)
    bar->center_module->music_cycle_timer = g_timeout_add(800, music_cycle_timer, bar->center_module);
    
    // Set up timers for all modules
    if (bar->wifi_module) {
        g_timeout_add_seconds(3, wifi_update_timer, bar->wifi_module);
        update_wifi_display(bar->wifi_module);
    }
    
    if (bar->temp_module) {
        g_timeout_add_seconds(2, temp_update_timer, bar->temp_module);
        update_temp_display(bar->temp_module);
    }
    
    if (bar->volume_module) {
        g_timeout_add_seconds(1, volume_update_timer, bar->volume_module);
        update_volume_display(bar->volume_module);
    }
    
    if (bar->brightness_module) {
        g_timeout_add_seconds(1, brightness_update_timer, bar->brightness_module);
        update_brightness_display(bar->brightness_module);
    }
    
    if (bar->bluetooth_module) {
        g_timeout_add_seconds(3, bluetooth_update_timer, bar->bluetooth_module);
        update_bluetooth_display(bar->bluetooth_module);
    }
    
    // Initial center module update
    update_center_display(bar->center_module);
    
    // Set initial tooltips
    update_battery_tooltip(bar, bar->current_percentage);
    
    return bar;
}

// Handle transparency on draw
gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    return FALSE;
}

// Callback for when window is realized
void on_window_realize(GtkWidget *widget, gpointer data) {
    BatteryBar *bar = (BatteryBar *)data;
    set_input_region(bar);
}

// Cleanup function for battery bar
void cleanup_battery_bar(BatteryBar *bar) {
    if (!bar) return;
    if (bar->update_timer > 0) {
        g_source_remove(bar->update_timer);
    }
    if (bar->center_module) {
        cleanup_center_module(bar->center_module);
    }
    
    // Cleanup all modules
    if (bar->wifi_module) {
        cleanup_wifi_module(bar->wifi_module);
    }
    if (bar->temp_module) {
        cleanup_temp_module(bar->temp_module);
    }
    if (bar->volume_module) {
        cleanup_volume_module(bar->volume_module);
    }
    if (bar->brightness_module) {
        cleanup_brightness_module(bar->brightness_module);
    }
    if (bar->bluetooth_module) {
        cleanup_bluetooth_module(bar->bluetooth_module);
    }
    
    g_free(bar);
}

// Cleanup function for workspaces module
void cleanup_workspaces_module(WorkspacesModule *workspaces) {
    if (!workspaces) return;
    if (workspaces->workspace_timer > 0) {
        g_source_remove(workspaces->workspace_timer);
    }
    if (workspaces->workspaces_collapse_timeout_id != 0) {
        g_source_remove(workspaces->workspaces_collapse_timeout_id);
    }
    g_free(workspaces);
}

// Check if album script is already running using lock file
gboolean is_album_script_running() {
    init_album_script_path();
    
    // Check if lock file exists
    if (access(album_script_lock_path, F_OK) == 0) {
        printf("DEBUG: Lock file exists: %s\n", album_script_lock_path);
        
        // Check if the PID in the lock file is still running
        FILE* fp = fopen(album_script_lock_path, "r");
        if (fp) {
            int pid;
            if (fscanf(fp, "%d", &pid) == 1) {
                // Check if process is still running
                char check_command[256];
                snprintf(check_command, sizeof(check_command), "kill -0 %d 2>/dev/null", pid);
                int result = system(check_command);
                fclose(fp);
                
                if (result == 0) {
                    printf("DEBUG: Script is running (PID: %d)\n", pid);
                    return TRUE;
                } else {
                    printf("DEBUG: Lock file exists but process %d is dead, removing lock\n", pid);
                    unlink(album_script_lock_path);
                    return FALSE;
                }
            }
            fclose(fp);
        }
    }
    
    printf("DEBUG: No lock file found, script not running\n");
    return FALSE;
}

// Kill any existing album script instances
void kill_existing_album_scripts() {
    printf("DEBUG: Killing any existing album_waybar.sh instances...\n");
    
    init_album_script_path();
    
    // Read PID from lock file and kill it
    if (access(album_script_lock_path, F_OK) == 0) {
        FILE* fp = fopen(album_script_lock_path, "r");
        if (fp) {
            int pid;
            if (fscanf(fp, "%d", &pid) == 1) {
                printf("DEBUG: Killing process %d from lock file\n", pid);
                char kill_command[256];
                snprintf(kill_command, sizeof(kill_command), "kill -9 %d 2>/dev/null", pid);
                system(kill_command);
            }
            fclose(fp);
        }
        // Remove lock file
        unlink(album_script_lock_path);
    }
    
    // Also kill any processes that might be running the script
    char kill_command[512];
    snprintf(kill_command, sizeof(kill_command), "pkill -f 'album_waybar.sh' 2>/dev/null");
    system(kill_command);
    
    // Wait a moment for processes to die
    usleep(200000); // 200ms
}

// Album script management functions
void start_album_script() {
    printf("DEBUG: start_album_script() called\n");
    
    // Initialize path if needed
    init_album_script_path();
    
    // Check if script exists
    if (access(album_script_path, F_OK) != 0) {
        printf("Album script not found at %s\n", album_script_path);
        return;
    }
    
    printf("DEBUG: About to start script: bash %s &\n", album_script_path);
    
    // Create a wrapper command that creates a lock file
    char wrapper_command[1024];
    snprintf(wrapper_command, sizeof(wrapper_command), 
        "bash -c 'echo $$ > %s; exec bash %s' &", 
        album_script_lock_path, album_script_path);
    
    printf("DEBUG: Wrapper command: %s\n", wrapper_command);
    
    // Start the wrapper command
    GError *error = NULL;
    gchar *argv[] = {"/bin/bash", "-c", wrapper_command, NULL};
    
    gboolean success = g_spawn_async(
        NULL,           // working directory
        argv,           // command line
        NULL,           // environment
        G_SPAWN_DO_NOT_REAP_CHILD,  // flags
        NULL,           // child setup function
        NULL,           // child setup data
        &album_script_pid,  // child PID
        &error
    );
    
    if (success) {
        printf("SUCCESS: Started album script wrapper (PID: %d)\n", album_script_pid);
        
        // Wait a moment for the lock file to be created
        usleep(500000); // 500ms
        
        // Check if lock file was created
        if (access(album_script_lock_path, F_OK) == 0) {
            printf("DEBUG: Lock file created successfully\n");
        } else {
            printf("DEBUG: Lock file not created\n");
        }
        
    } else {
        printf("ERROR: Failed to start album script: %s\n", error->message);
        g_error_free(error);
        album_script_pid = 0;
    }
}

void stop_album_script() {
    printf("Stopping album script...\n");
    
    // Kill any running album script processes
    char command[512];
    snprintf(command, sizeof(command), "pkill -f 'bash.*album_waybar.sh' > /dev/null 2>&1");
    system(command);
    
    // Also try to kill our tracked PID if it exists
    if (album_script_pid != 0) {
        printf("Stopping tracked album script (PID: %d)\n", album_script_pid);
        
        // Try to terminate gracefully first
        if (kill(album_script_pid, SIGTERM) == 0) {
            // Wait a bit for graceful termination
            usleep(500000); // 500ms
            
            // Check if still running
            if (kill(album_script_pid, 0) == 0) {
                // Force kill if still running
                kill(album_script_pid, SIGKILL);
            }
        }
        
        album_script_pid = 0;
    }
}

gboolean album_script_monitor_timer(gpointer data) {
    printf("DEBUG: Album script monitor timer running...\n");
    
    // Initialize path if needed
    init_album_script_path();
    
    // Check if script exists
    if (access(album_script_path, F_OK) != 0) {
        printf("Album script not found at %s, skipping...\n", album_script_path);
        return TRUE; // Continue monitoring, script might be created later
    }
    
    printf("DEBUG: Album script exists at %s\n", album_script_path);
    
    // Only start the script once
    if (!album_script_started) {
        printf("DEBUG: Starting album script for the first time...\n");
        
        // Kill any existing instances first
        kill_existing_album_scripts();
        
        // Start the script directly
        GError *error = NULL;
        gchar *argv[] = {"/bin/bash", album_script_path, NULL};
        
        gboolean success = g_spawn_async(
            NULL,           // working directory
            argv,           // command line
            NULL,           // environment
            G_SPAWN_DO_NOT_REAP_CHILD,  // flags
            NULL,           // child setup function
            NULL,           // child setup data
            &album_script_pid,  // child PID
            &error
        );
        
        if (success) {
            printf("SUCCESS: Started album script (PID: %d)\n", album_script_pid);
            album_script_started = TRUE;
        } else {
            printf("ERROR: Failed to start album script: %s\n", error->message);
            g_error_free(error);
            album_script_pid = 0;
        }
    } else {
        printf("DEBUG: Album script already started, skipping...\n");
    }
    
    return TRUE; // Continue timer
}

int main(int argc, char *argv[]) {
    // Set up UTF-8 locale for proper character handling
    setlocale(LC_ALL, "");
    if (!setlocale(LC_CTYPE, "en_US.UTF-8")) {
        // Fallback to C.UTF-8 if en_US.UTF-8 is not available
        setlocale(LC_CTYPE, "C.UTF-8");
    }
    
    gtk_init(&argc, &argv);
    
    // Initialize screen scaling based on resolution
    init_screen_scaling();
    
    // Start the standalone Qt SNI watcher (same as the old working version)
    const char *sni_watcher_path = "/usr/bin/ely-sni-watcher";
    if (access(sni_watcher_path, X_OK) == 0) {
        GError *error = NULL;
        gchar *argv_sni[] = { (gchar*)sni_watcher_path, NULL };
        if (g_spawn_async(NULL, argv_sni, NULL, G_SPAWN_DEFAULT, NULL, NULL, &sni_watcher_pid, &error)) {
            g_print("SNI Watcher started successfully (PID: %d)\n", sni_watcher_pid);
        } else {
            g_printerr("Warning: Failed to start SNI Watcher: %s\n", error->message);
            g_error_free(error);
        }
    } else {
        g_printerr("Warning: SNI Watcher not found at %s\n", sni_watcher_path);
    }
    
    // Initialize theme detection
    current_theme = detect_current_theme();
    
    // Initialize variant detection for light theme
    if (current_theme == THEME_LIGHT) {
        current_variant = detect_light_variant();
        // If detection fails, default to ely (0)
        if (current_variant == -1) {
            current_variant = 0;
        }
    } else {
        current_variant = -1;
    }
    
    g_print("Initial theme detected: %s", (current_theme == THEME_DARK) ? "Dark" : "Light");
    if (current_theme == THEME_LIGHT) {
        if (current_variant == 1) {
            g_print(" (cyrene)");
        } else {
            g_print(" (ely)");
        }
    }
    g_print("\n");
    
    // Apply CSS styling
    apply_css();
    
    // Start album script monitoring (check every 2 seconds)
    album_script_timer = g_timeout_add_seconds(2, album_script_monitor_timer, NULL);
    
    // Create battery bar
    BatteryBar *bar = create_battery_bar();
    
    // Set up theme checking timer (check every 2 seconds for theme changes)
    theme_check_timer = g_timeout_add_seconds(2, theme_check_timer_callback, bar);
    
    // Create independent workspaces module
    WorkspacesModule *workspaces = create_workspaces_module();
    
    // Create independent window module
    WindowModuleWindow *window_win = create_window_module_window();
    
    // Create independent tray module
    TrayModule *tray = create_tray_module();
    
    // Set global workspaces pointer for immediate updates
    global_workspaces = workspaces;
    
    // Connect draw signal for transparency
    g_signal_connect(G_OBJECT(bar->window), "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(G_OBJECT(workspaces->window), "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(G_OBJECT(bar->center_module->window), "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(G_OBJECT(window_win->window), "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(G_OBJECT(tray->window), "draw", G_CALLBACK(on_draw), NULL);
    
    // Connect realize signal to set input region when window is ready
    g_signal_connect(bar->window, "realize", G_CALLBACK(on_window_realize), bar);
    
    // Connect destroy signals
    g_signal_connect(bar->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(bar->window, "destroy", G_CALLBACK(cleanup_battery_bar), bar);
    g_signal_connect(workspaces->window, "destroy", G_CALLBACK(cleanup_workspaces_module), workspaces);
    g_signal_connect(bar->center_module->window, "destroy", G_CALLBACK(cleanup_center_module), bar->center_module);
    g_signal_connect(window_win->window, "destroy", G_CALLBACK(cleanup_window_module_window), window_win);
    g_signal_connect(tray->window, "destroy", G_CALLBACK(cleanup_tray_module), tray);
    
    // Set up timer to update workspaces every 200ms for instant responsiveness
    workspaces->workspace_timer = g_timeout_add(200, workspace_update_timer, workspaces);
    
    // Initial workspace display update
    update_workspace_display(workspaces);
    
    
    // Show battery bar first
    gtk_widget_show_all(bar->window);
    
    // Show center module window
    gtk_widget_show_all(bar->center_module->window);
    
    // Show workspaces window after battery bar to ensure it appears on top
    gtk_widget_show_all(workspaces->window);
    
    // Show window module window
    gtk_widget_show_all(window_win->window);
    
    // Show tray module window
    gtk_widget_show_all(tray->window);
    
    // Start GTK main loop
    gtk_main();
    
    // Cleanup theme timer
    if (theme_check_timer > 0) {
        g_source_remove(theme_check_timer);
    }
    
    // Cleanup album script timer and stop script
    if (album_script_timer > 0) {
        g_source_remove(album_script_timer);
    }
    stop_album_script();
    
    // Cleanup album script path and lock file
    if (album_script_path) {
        g_free(album_script_path);
    }
    if (album_script_lock_path) {
        g_free(album_script_lock_path);
    }
    
    // Cleanup SNI watcher process
    if (sni_watcher_pid > 0) {
        kill(sni_watcher_pid, SIGTERM);
    }
    
    return 0;
}