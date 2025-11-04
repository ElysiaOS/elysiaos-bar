// Window Module for Battery Bar
// Compile with: gcc -c window-module.c `pkg-config --cflags --libs gtk+-3.0`

#include "window-module.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;
#include <time.h>
#include <json-c/json.h>

// Window module implementation

// Function to find system app icon file
const char* find_system_app_icon(const char* app_name) {
    static char icon_path[512];
    const char* home = getenv("HOME");
    
    // First try direct icon files
    const char* icon_locations[] = {
        "%s/.local/share/icons/hicolor/48x48/apps/%s.png",
        "%s/.local/share/icons/hicolor/32x32/apps/%s.png",
        "%s/.local/share/icons/hicolor/24x24/apps/%s.png",
        "/usr/share/pixmaps/%s.png",
        "/usr/share/icons/hicolor/48x48/apps/%s.png",
        "/usr/share/icons/hicolor/32x32/apps/%s.png",
        "/usr/share/icons/hicolor/24x24/apps/%s.png",
        NULL
    };
    
    // Try direct icon files first
    for (int i = 0; icon_locations[i] != NULL; i++) {
        snprintf(icon_path, sizeof(icon_path), icon_locations[i], home, app_name);
        if (access(icon_path, F_OK) == 0) {
            return icon_path;
        }
    }
    
    // If no direct icon found, try desktop files
    const char* desktop_locations[] = {
        "%s/.local/share/applications/%s.desktop",
        "/usr/share/applications/%s.desktop",
        "/var/lib/flatpak/exports/share/applications/%s.desktop",
        NULL
    };
    
    for (int i = 0; desktop_locations[i] != NULL; i++) {
        if (i == 0) {
            // First location needs both home and app_name
            snprintf(icon_path, sizeof(icon_path), desktop_locations[i], home, app_name);
        } else {
            // Other locations only need app_name
            snprintf(icon_path, sizeof(icon_path), desktop_locations[i], app_name);
        }
        
        if (access(icon_path, F_OK) == 0) {
            // Parse desktop file to get icon name
            FILE* fp = fopen(icon_path, "r");
            if (fp) {
                char line[256];
                char icon_name[128] = {0};
                
                while (fgets(line, sizeof(line), fp)) {
                    if (strncmp(line, "Icon=", 5) == 0) {
                        char* icon = line + 5;
                        // Remove newline and whitespace
                        icon[strcspn(icon, "\n\r")] = '\0';
                        strncpy(icon_name, icon, sizeof(icon_name) - 1);
                        icon_name[sizeof(icon_name) - 1] = '\0';
                        break;
                    }
                }
                fclose(fp);
                
                // If we found an icon name, try to find the actual icon file
                if (strlen(icon_name) > 0) {
                    // Try the exact icon name first
                    for (int j = 0; icon_locations[j] != NULL; j++) {
                        if (j < 3) {
                            // First 3 locations need home directory
                            snprintf(icon_path, sizeof(icon_path), icon_locations[j], home, icon_name);
                        } else {
                            // Other locations don't need home directory
                            snprintf(icon_path, sizeof(icon_path), icon_locations[j], icon_name);
                        }
                        if (access(icon_path, F_OK) == 0) {
                            return icon_path;
                        }
                    }
                    
                    // Also try with .png extension if it doesn't have one
                    if (strstr(icon_name, ".png") == NULL && strstr(icon_name, ".svg") == NULL) {
                        char icon_with_ext[256];
                        snprintf(icon_with_ext, sizeof(icon_with_ext), "%s.png", icon_name);
                        
                        for (int j = 0; icon_locations[j] != NULL; j++) {
                            if (j < 3) {
                                // First 3 locations need home directory
                                snprintf(icon_path, sizeof(icon_path), icon_locations[j], home, icon_with_ext);
                            } else {
                                // Other locations don't need home directory
                                snprintf(icon_path, sizeof(icon_path), icon_locations[j], icon_with_ext);
                            }
                            if (access(icon_path, F_OK) == 0) {
                                return icon_path;
                            }
                        }
                    }
                }
            }
        }
    }
    
    return NULL;
}

// Simple function to get app icon using GTK icon theme with system fallback
GdkPixbuf* get_app_icon_pixbuf(const char* app_name) {
    if (!app_name || strlen(app_name) == 0) {
        return NULL;
    }
    
    GtkIconTheme *icon_theme = gtk_icon_theme_get_default();
    GdkPixbuf* icon = NULL;
    GError* error = NULL;
    
    // First try GTK theme
    icon = gtk_icon_theme_load_icon(icon_theme, app_name, 25, 
                                   GTK_ICON_LOOKUP_FORCE_SIZE, &error);
    
    if (error) {
        g_error_free(error);
        error = NULL;
    }
    
    if (icon) {
        return icon;
    }
    
    // If no icon found, try lowercase
    if (!icon) {
        char* lower_name = g_ascii_strdown(app_name, -1);
        icon = gtk_icon_theme_load_icon(icon_theme, lower_name, 25, 
                                       GTK_ICON_LOOKUP_FORCE_SIZE, &error);
        g_free(lower_name);
        
        if (error) {
            g_error_free(error);
            error = NULL;
        }
    }
    
    if (icon) {
        return icon;
    }
    
    // If still no icon, try to find system app icon
    if (!icon) {
        const char* icon_path = find_system_app_icon(app_name);
        if (icon_path) {
            icon = gdk_pixbuf_new_from_file_at_scale(icon_path, 25, 25, TRUE, &error);
            if (error) {
                g_error_free(error);
                error = NULL;
            } else {
                return icon;
            }
        }
    }
    
    // If still no icon, try lowercase for system icon
    if (!icon) {
        char* lower_name = g_ascii_strdown(app_name, -1);
        const char* icon_path = find_system_app_icon(lower_name);
        if (icon_path) {
            icon = gdk_pixbuf_new_from_file_at_scale(icon_path, 25, 25, TRUE, &error);
            if (error) {
                g_error_free(error);
                error = NULL;
            } else {
                g_free(lower_name);
                return icon;
            }
        }
        g_free(lower_name);
    }
    
    // If still no icon, use default
    if (!icon) {
        icon = gtk_icon_theme_load_icon(icon_theme, "application-x-executable", 25, 
                                       GTK_ICON_LOOKUP_FORCE_SIZE, &error);
        if (error) {
            g_error_free(error);
        }
    }
    
    return icon;
}

// Get active window information from Hyprland (optimized for speed)
void get_active_window_info(WindowModule* window) {
    if (!window) return;
    
    // Use a more efficient command that only gets what we need
    FILE* fp = popen("hyprctl activewindow -j | jq -r '.title, .class' 2>/dev/null", "r");
    if (!fp) {
        strcpy(window->window_title, "No Window");
        strcpy(window->app_name, "Unknown");
        strcpy(window->window_class, "Unknown");
        return;
    }
    
    char title_line[256];
    char class_line[64];
    
    // Read title and class directly
    if (fgets(title_line, sizeof(title_line), fp) && fgets(class_line, sizeof(class_line), fp)) {
        // Remove newlines
        title_line[strcspn(title_line, "\n")] = '\0';
        class_line[strcspn(class_line, "\n")] = '\0';
        
        // Handle "null" values from jq
        if (strcmp(title_line, "null") == 0) {
            strcpy(window->window_title, "No Title");
        } else {
            // Truncate title to 20 characters
            strncpy(window->window_title, title_line, 19);
            window->window_title[19] = '\0';
        }
        
        if (strcmp(class_line, "null") == 0) {
            strcpy(window->app_name, "Unknown");
            strcpy(window->window_class, "Unknown");
        } else {
            strncpy(window->app_name, class_line, 31);
            window->app_name[31] = '\0';
            strncpy(window->window_class, class_line, 31);
            window->window_class[31] = '\0';
        }
    } else {
        strcpy(window->window_title, "No Window");
        strcpy(window->app_name, "Unknown");
        strcpy(window->window_class, "Unknown");
    }
    
    pclose(fp);
}

// Get window tooltip information
void get_window_tooltip_info(char* tooltip_text, size_t buffer_size, WindowModule* window) {
    if (!window) return;
    
    snprintf(tooltip_text, buffer_size, 
        "Active Window: %s\n"
        "Application: %s\n"
        "Class: %s",
        window->window_title, window->app_name, window->window_class);
}

// Timer callback for updating window module
gboolean window_update_timer(gpointer data) {
    WindowModule *window = (WindowModule *)data;
    update_window_display(window);
    return TRUE; // Continue timer
}

// Update window display
void update_window_display(WindowModule* window) {
    if (!window) return;
    
    // Store previous values for change detection
    static char last_app_name[32] = {0};
    static char last_window_title[64] = {0};
    
    // Get active window info
    get_active_window_info(window);
    
    // Check if anything changed
    gboolean app_changed = (strcmp(last_app_name, window->app_name) != 0);
    gboolean title_changed = (strcmp(last_window_title, window->window_title) != 0);
    
    // Only update if something changed
    if (app_changed || title_changed) {
        // Update icon only if app changed
        if (app_changed) {
            GdkPixbuf *icon_pixbuf = get_app_icon_pixbuf(window->app_name);
            if (icon_pixbuf) {
                gtk_image_set_from_pixbuf(GTK_IMAGE(window->window_icon), icon_pixbuf);
                g_object_unref(icon_pixbuf);
            }
            strncpy(last_app_name, window->app_name, sizeof(last_app_name) - 1);
            last_app_name[sizeof(last_app_name) - 1] = '\0';
        }
        
        // Update label only if title changed
        if (title_changed) {
            gtk_label_set_text(GTK_LABEL(window->window_label), window->window_title);
            strncpy(last_window_title, window->window_title, sizeof(last_window_title) - 1);
            last_window_title[sizeof(last_window_title) - 1] = '\0';
        }
    }
}

// Window click handler
void on_window_clicked(GtkWidget *widget, gpointer data) {
    WindowModule* window = (WindowModule*)data;
    printf("Window module clicked! Title: %s, App: %s\n", window->window_title, window->app_name);
    // Could launch a window manager or focus tool here
}

// Window tooltip update timer
gboolean window_tooltip_update_timer(gpointer data) {
    WindowModule* window = (WindowModule*)data;
    if (window->tooltip_active) {
        char tooltip_text[512];
        get_window_tooltip_info(tooltip_text, sizeof(tooltip_text), window);
        gtk_widget_set_tooltip_text(window->window_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// Window hover enter handler for tooltip updates
gboolean on_window_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    WindowModule* window = (WindowModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        window->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_window_tooltip_info(tooltip_text, sizeof(tooltip_text), window);
        gtk_widget_set_tooltip_text(window->window_container, tooltip_text);
        
        // Start tooltip update timer (every 2 seconds)
        if (window->tooltip_update_timer == 0) {
            window->tooltip_update_timer = g_timeout_add_seconds(2, window_tooltip_update_timer, window);
        }
    }
    return FALSE;
}

// Window hover leave handler
gboolean on_window_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    WindowModule* window = (WindowModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        window->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (window->tooltip_update_timer > 0) {
            g_source_remove(window->tooltip_update_timer);
            window->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Create window module
WindowModule* create_window_module() {
    WindowModule *window = g_malloc0(sizeof(WindowModule));
    
    // Create window container as a button (like other modules)
    window->window_container = gtk_button_new();
    gtk_widget_set_name(window->window_container, "window-container");
    gtk_widget_set_halign(window->window_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(window->window_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(window->window_container, FALSE);
    gtk_widget_set_sensitive(window->window_container, TRUE);
    
    // Create inner horizontal box for icon and label
    GtkWidget *window_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(window_hbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(window_hbox, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(window->window_container), window_hbox);
    
    // Create window icon
    window->window_icon = gtk_image_new();
    gtk_widget_set_name(window->window_icon, "window-icon");
    gtk_widget_set_size_request(window->window_icon, 25, 25);
    gtk_box_pack_start(GTK_BOX(window_hbox), window->window_icon, FALSE, FALSE, 0);
    
    // Create window label
    window->window_label = gtk_label_new("No Window");
    gtk_widget_set_name(window->window_label, "window-label");
    gtk_box_pack_start(GTK_BOX(window_hbox), window->window_label, FALSE, FALSE, 0);
    
    // Initialize values
    strcpy(window->window_title, "No Window");
    strcpy(window->app_name, "Unknown");
    strcpy(window->window_class, "Unknown");
    window->tooltip_update_timer = 0;
    window->tooltip_active = FALSE;
    
    // Connect click handler
    g_signal_connect(window->window_container, "clicked", G_CALLBACK(on_window_clicked), window);
    
    // Connect hover handlers for tooltip updates
    g_signal_connect(window->window_container, "enter-notify-event", G_CALLBACK(on_window_hover_enter), window);
    g_signal_connect(window->window_container, "leave-notify-event", G_CALLBACK(on_window_hover_leave), window);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(window->window_container, "Active Window\nLoading...");
    
    return window;
}

// Cleanup function for window module
void cleanup_window_module(WindowModule *window) {
    if (!window) return;
    if (window->window_update_timer > 0) {
        g_source_remove(window->window_update_timer);
    }
    if (window->tooltip_update_timer > 0) {
        g_source_remove(window->tooltip_update_timer);
    }
    g_free(window);
}

// Helper function to get the container widget
GtkWidget* window_module_get_container(WindowModule* window) {
    if (!window) return NULL;
    return window->window_container;
}

// Apply window module CSS styling
void apply_window_module_css(GtkCssProvider *provider) {
    const char *window_css = 
        "#window-container {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: 20px;"
        "    padding: 4px 8px;"
        "    margin-left: 0px;"
        "    margin-right: 0px;"
        "    margin-bottom: 13px;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#window-container:hover {"
        "    background-color: rgba(254, 208, 244, 0.8);"
        "    background: rgba(254, 208, 244, 0.8);"
        "    border: none;"
        "    box-shadow: 0 4px 8px rgba(0, 0, 0, 0.1);"
        "    border-radius: 21px;"
        "    transform: scale(1.05);"
        "}"
        "#window-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 2px 4px rgba(0, 0, 0, 0.2);"
        "    border-radius: 20px;"
        "    transform: scale(0.98);"
        "}"
        "#window-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#window-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    text-shadow: 1px 1px 2px #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: 4px;"
        "    max-width: 150px;"
        "    white-space: nowrap;"
        "    overflow: hidden;"
        "    text-overflow: ellipsis;"
        "}";
    
    gtk_css_provider_load_from_data(provider, window_css, -1, NULL);
}
