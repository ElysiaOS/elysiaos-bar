// WiFi Module for Battery Bar
// Compile with: gcc -c wifi-module.c `pkg-config --cflags --libs gtk+-3.0`

#include "wifi-module.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <dirent.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;

// WiFi module implementation

// Helper function to check if a network interface is UP and has an IP address
static gboolean is_interface_up(const char* interface) {
    if (!interface || strlen(interface) == 0) return FALSE;
    
    // Check if interface is UP
    char operstate_path[512];
    snprintf(operstate_path, sizeof(operstate_path), "/sys/class/net/%s/operstate", interface);
    FILE* fp = fopen(operstate_path, "r");
    if (fp) {
        char state[16];
        if (fgets(state, sizeof(state), fp) != NULL) {
            state[strcspn(state, "\n")] = '\0';
            fclose(fp);
            if (strcmp(state, "up") != 0) {
                return FALSE;
            }
        } else {
            fclose(fp);
            return FALSE;
        }
    } else {
        return FALSE;
    }
    
    // Check if interface has an IP address
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "ip -4 addr show %s 2>/dev/null | grep -q 'inet '", interface);
    int result = system(cmd);
    return (result == 0);
}

// Get the active network interface name (WiFi or Ethernet)
static char* get_active_interface() {
    static char interface[64] = "";
    DIR *dir;
    struct dirent *entry;
    
    // Priority: WiFi interfaces first, then Ethernet
    const char* wifi_patterns[] = {"wlan", "wifi", "wlp", "wifi0", NULL};
    const char* eth_patterns[] = {"eth", "enp", "ens", "eno", "enx", NULL};
    
    // First try to find WiFi interface
    dir = opendir("/sys/class/net");
    if (dir) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] == '.') continue;
            
            // Skip loopback
            if (strcmp(entry->d_name, "lo") == 0) continue;
            
            // Check if it matches WiFi pattern
            for (int i = 0; wifi_patterns[i] != NULL; i++) {
                if (strstr(entry->d_name, wifi_patterns[i]) != NULL) {
                    if (is_interface_up(entry->d_name)) {
                        strncpy(interface, entry->d_name, sizeof(interface) - 1);
                        interface[sizeof(interface) - 1] = '\0';
                        closedir(dir);
                        return interface;
                    }
                }
            }
        }
        rewinddir(dir);
        
        // If no WiFi found, try Ethernet
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] == '.') continue;
            if (strcmp(entry->d_name, "lo") == 0) continue;
            
            // Check if it matches Ethernet pattern
            for (int i = 0; eth_patterns[i] != NULL; i++) {
                if (strstr(entry->d_name, eth_patterns[i]) != NULL) {
                    if (is_interface_up(entry->d_name)) {
                        strncpy(interface, entry->d_name, sizeof(interface) - 1);
                        interface[sizeof(interface) - 1] = '\0';
                        closedir(dir);
                        return interface;
                    }
                }
            }
        }
        closedir(dir);
    }
    
    return NULL;
}

// Check if WiFi is connected (specifically WiFi, not Ethernet)
static gboolean is_wifi_specifically() {
    char* interface = get_active_interface();
    if (!interface) return FALSE;
    
    // Check if interface name suggests WiFi
    if (strstr(interface, "wlan") != NULL ||
        strstr(interface, "wifi") != NULL ||
        strstr(interface, "wlp") != NULL ||
        strstr(interface, "wifi0") != NULL) {
        // Double-check with iwgetid
        FILE* fp = popen("iwgetid -r 2>/dev/null", "r");
        if (fp) {
            char ssid[128];
            gboolean connected = FALSE;
            if (fgets(ssid, sizeof(ssid), fp) != NULL) {
                ssid[strcspn(ssid, "\n")] = '\0';
                connected = (strlen(ssid) > 0);
            }
            pclose(fp);
            if (connected) return TRUE;
        }
        // Even if iwgetid fails, if interface is up and has IP, consider it WiFi
        return TRUE;
    }
    
    return FALSE;
}

// Check if any network is connected (WiFi or Ethernet)
static gboolean is_network_connected() {
    char* interface = get_active_interface();
    return (interface != NULL && strlen(interface) > 0);
}

// Function to get WiFi icon path
const char* get_wifi_icon_path(int signal_strength) {
    static char path[256];
    const char* home = getenv("HOME");
    
    // Map signal strength to icon (1-5, where 5 is best)
    int icon_num = signal_strength;
    if (icon_num < 1) icon_num = 1;
    if (icon_num > 5) icon_num = 5;
    
    snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/wifi%d.png", home, icon_num);
    return path;
}

// Check if WiFi is connected (or Ethernet as fallback)
gboolean is_wifi_connected() {
    // Check for any network connection (WiFi or Ethernet)
    return is_network_connected();
}

// Get WiFi signal strength (1-5 scale)
int get_wifi_signal_strength() {
    // Check if any network is connected first
    if (!is_network_connected()) {
        return 0; // Special value for disconnected
    }
    
    // If connected via Ethernet, return full signal (5)
    char* interface = get_active_interface();
    if (interface && !is_wifi_specifically()) {
        return 5; // Ethernet connection - full signal
    }
    
    // For WiFi, get actual signal strength
    FILE* fp = popen("iwconfig 2>/dev/null | grep -o 'Signal level=[^ ]*' | grep -o '[0-9]*' | head -1", "r");
    if (!fp) return 3; // Default to medium signal if we can't read
    
    int signal_level = 1;
    if (fscanf(fp, "%d", &signal_level) == 1) {
        // Convert dBm to 1-5 scale
        // Typical WiFi signal levels: -30dBm (excellent) to -90dBm (poor)
        if (signal_level >= -30) {
            signal_level = 5; // Excellent
        } else if (signal_level >= -50) {
            signal_level = 4; // Good
        } else if (signal_level >= -70) {
            signal_level = 3; // Fair
        } else if (signal_level >= -80) {
            signal_level = 2; // Poor
        } else {
            signal_level = 1; // Very poor
        }
    } else {
        // If we can't read signal but interface is up, assume medium
        signal_level = 3;
    }
    
    pclose(fp);
    return signal_level;
}

// Get WiFi bandwidth (works for both WiFi and Ethernet)
void get_wifi_bandwidth(char* bandwidth_text) {
    // Check if any network is connected first
    if (!is_network_connected()) {
        strcpy(bandwidth_text, "DISC");
        return;
    }
    
    // Get the active interface name
    char* interface = get_active_interface();
    if (!interface) {
        strcpy(bandwidth_text, "0KB/S");
        return;
    }
    
    // Read bytes from /proc/net/dev for the specific interface
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "cat /proc/net/dev | grep '%s' | awk '{print $2}'", interface);
    FILE* fp = popen(cmd, "r");
    if (!fp) {
        strcpy(bandwidth_text, "0KB/S");
        return;
    }
    
    static unsigned long long last_bytes = 0;
    static time_t last_time = 0;
    unsigned long long current_bytes = 0;
    time_t current_time = time(NULL);
    
    if (fscanf(fp, "%llu", &current_bytes) == 1) {
        if (last_time > 0 && current_time > last_time) {
            // Calculate bytes per second
            unsigned long long bytes_per_sec = (current_bytes - last_bytes) / (current_time - last_time);
            
            if (bytes_per_sec < 1024) {
                snprintf(bandwidth_text, 32, "%lluB/S", bytes_per_sec);
            } else if (bytes_per_sec < 1024 * 1024) {
                snprintf(bandwidth_text, 32, "%.1fKB/S", bytes_per_sec / 1024.0);
            } else {
                snprintf(bandwidth_text, 32, "%.1fMB/S", bytes_per_sec / (1024.0 * 1024.0));
            }
        } else {
            strcpy(bandwidth_text, "0KB/S");
        }
        
        last_bytes = current_bytes;
        last_time = current_time;
    } else {
        strcpy(bandwidth_text, "0KB/S");
    }
    
    pclose(fp);
}

// Get WiFi tooltip information (works for both WiFi and Ethernet)
void get_wifi_tooltip_info(char* tooltip_text, size_t buffer_size) {
    // Check if any network is connected first
    if (!is_network_connected()) {
        snprintf(tooltip_text, buffer_size, 
            "Network Status: Disconnected\n"
            "No network connection available");
        return;
    }
    
    char* interface = get_active_interface();
    gboolean is_wifi = is_wifi_specifically();
    
    char connection_name[128] = "Unknown";
    char signal_strength[32] = "Unknown";
    char up_speed[64] = "0 B/s";
    char down_speed[64] = "0 B/s";
    char total_speed[64] = "0 B/s";
    
    if (is_wifi) {
        // Get SSID for WiFi
        FILE* fp = popen("iwgetid -r 2>/dev/null", "r");
        if (fp) {
            if (fgets(connection_name, sizeof(connection_name), fp) != NULL) {
                connection_name[strcspn(connection_name, "\n")] = '\0';
            }
            pclose(fp);
        }
        if (strlen(connection_name) == 0) {
            snprintf(connection_name, sizeof(connection_name), "%s (WiFi)", interface ? interface : "Unknown");
        }
        
        // Get signal strength for WiFi
        fp = popen("iwconfig 2>/dev/null | grep -o 'Signal level=[^ ]*' | grep -o '[0-9]*' | head -1", "r");
        if (fp) {
            int signal_level;
            if (fscanf(fp, "%d", &signal_level) == 1) {
                snprintf(signal_strength, sizeof(signal_strength), "%d dBm", signal_level);
            }
            pclose(fp);
        }
        if (strcmp(signal_strength, "Unknown") == 0) {
            strcpy(signal_strength, "N/A");
        }
    } else {
        // For Ethernet
        if (interface) {
            snprintf(connection_name, sizeof(connection_name), "%s (Ethernet)", interface);
        } else {
            strcpy(connection_name, "Ethernet");
        }
        strcpy(signal_strength, "N/A (Wired)");
    }
    
    // Get network speeds (using /proc/net/dev for real-time speeds)
    if (interface) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "cat /proc/net/dev | grep '%s'", interface);
        FILE* fp = popen(cmd, "r");
        if (fp) {
            char line[512];
            if (fgets(line, sizeof(line), fp) != NULL) {
                unsigned long long rx_bytes, tx_bytes;
                if (sscanf(line, "%*s %llu %*d %*d %*d %*d %*d %*d %*d %llu", &rx_bytes, &tx_bytes) == 2) {
                    static unsigned long long last_rx = 0, last_tx = 0;
                    static time_t last_time = 0;
                    time_t now = time(NULL);
                    
                    if (last_time > 0 && now > last_time) {
                        unsigned long long rx_speed = (rx_bytes - last_rx) / (now - last_time);
                        unsigned long long tx_speed = (tx_bytes - last_tx) / (now - last_time);
                        unsigned long long total_speed_val = rx_speed + tx_speed;
                        
                        // Format download speed
                        if (rx_speed >= 1024 * 1024) {
                            snprintf(down_speed, sizeof(down_speed), "%.1f MB/s", rx_speed / (1024.0 * 1024.0));
                        } else if (rx_speed >= 1024) {
                            snprintf(down_speed, sizeof(down_speed), "%.1f KB/s", rx_speed / 1024.0);
                        } else {
                            snprintf(down_speed, sizeof(down_speed), "%llu B/s", rx_speed);
                        }
                        
                        // Format upload speed
                        if (tx_speed >= 1024 * 1024) {
                            snprintf(up_speed, sizeof(up_speed), "%.1f MB/s", tx_speed / (1024.0 * 1024.0));
                        } else if (tx_speed >= 1024) {
                            snprintf(up_speed, sizeof(up_speed), "%.1f KB/s", tx_speed / 1024.0);
                        } else {
                            snprintf(up_speed, sizeof(up_speed), "%llu B/s", tx_speed);
                        }
                        
                        // Format total speed
                        if (total_speed_val >= 1024 * 1024) {
                            snprintf(total_speed, sizeof(total_speed), "%.1f MB/s", total_speed_val / (1024.0 * 1024.0));
                        } else if (total_speed_val >= 1024) {
                            snprintf(total_speed, sizeof(total_speed), "%.1f KB/s", total_speed_val / 1024.0);
                        } else {
                            snprintf(total_speed, sizeof(total_speed), "%llu B/s", total_speed_val);
                        }
                        
                        last_rx = rx_bytes;
                        last_tx = tx_bytes;
                    }
                    last_time = now;
                }
            }
            pclose(fp);
        }
    }
    
    // Format tooltip (works for both WiFi and Ethernet)
    if (is_wifi) {
        snprintf(tooltip_text, buffer_size, 
            "SSID: %s\n"
            "Signal Strength: %s\n"
            "Upload Speed: %s\n"
            "Download Speed: %s\n"
            "Total Speed: %s",
            connection_name, signal_strength, up_speed, down_speed, total_speed);
    } else {
        snprintf(tooltip_text, buffer_size, 
            "Connection: %s\n"
            "Signal Strength: %s\n"
            "Upload Speed: %s\n"
            "Download Speed: %s\n"
            "Total Speed: %s",
            connection_name, signal_strength, up_speed, down_speed, total_speed);
    }
}

// Timer callback for updating WiFi module
gboolean wifi_update_timer(gpointer data) {
    WiFiModule *wifi = (WiFiModule *)data;
    update_wifi_display(wifi);
    return TRUE; // Continue timer
}

// Update WiFi display
void update_wifi_display(WiFiModule* wifi) {
    if (!wifi) return;
    
    // Get signal strength
    wifi->signal_strength = get_wifi_signal_strength();
    
    // Get bandwidth
    get_wifi_bandwidth(wifi->bandwidth_text);
    
    // Update icon - use wifi1.png for disconnected (signal_strength = 0)
    int icon_num = wifi->signal_strength;
    if (icon_num == 0) {
        icon_num = 1; // Use wifi1.png for disconnected
    }
    
    const char* icon_path = get_wifi_icon_path(icon_num);
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(25), scale_size(25), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(wifi->wifi_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    // Update label
    gtk_label_set_text(GTK_LABEL(wifi->wifi_label), wifi->bandwidth_text);
}

// WiFi click handler
void on_wifi_clicked(GtkWidget *widget, gpointer data) {
    WiFiModule* wifi = (WiFiModule*)data;
    printf("WiFi module clicked! Signal: %d, Bandwidth: %s\n", wifi->signal_strength, wifi->bandwidth_text);
    // Launch elysia-widget-daemon with wifi control
    g_spawn_command_line_async("elysia-widget-daemon --wifi-control", NULL);
}

// WiFi tooltip update timer
gboolean wifi_tooltip_update_timer(gpointer data) {
    WiFiModule* wifi = (WiFiModule*)data;
    if (wifi->tooltip_active) {
        char tooltip_text[512];
        get_wifi_tooltip_info(tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(wifi->wifi_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// WiFi hover enter handler for tooltip updates
gboolean on_wifi_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    WiFiModule* wifi = (WiFiModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        wifi->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_wifi_tooltip_info(tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(wifi->wifi_container, tooltip_text);
        
        // Start tooltip update timer (every 2 seconds)
        if (wifi->tooltip_update_timer == 0) {
            wifi->tooltip_update_timer = g_timeout_add_seconds(2, wifi_tooltip_update_timer, wifi);
        }
    }
    return FALSE;
}

// WiFi hover leave handler
gboolean on_wifi_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    WiFiModule* wifi = (WiFiModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        wifi->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (wifi->tooltip_update_timer > 0) {
            g_source_remove(wifi->tooltip_update_timer);
            wifi->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Create WiFi module
WiFiModule* create_wifi_module() {
    WiFiModule *wifi = g_malloc0(sizeof(WiFiModule));
    
    // Create WiFi container as a button (like settings button)
    wifi->wifi_container = gtk_button_new();
    gtk_widget_set_name(wifi->wifi_container, "wifi-container");
    gtk_widget_set_halign(wifi->wifi_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(wifi->wifi_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(wifi->wifi_container, FALSE);
    gtk_widget_set_sensitive(wifi->wifi_container, TRUE);
    
    // Create inner horizontal box for icon and label
    GtkWidget *wifi_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(wifi_hbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(wifi_hbox, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(wifi->wifi_container), wifi_hbox);
    
    // Create WiFi icon
    wifi->wifi_icon = gtk_image_new();
    gtk_widget_set_name(wifi->wifi_icon, "wifi-icon");
    gtk_widget_set_size_request(wifi->wifi_icon, scale_size(25), scale_size(25));
    gtk_box_pack_start(GTK_BOX(wifi_hbox), wifi->wifi_icon, FALSE, FALSE, 0);
    
    // Create WiFi label
    wifi->wifi_label = gtk_label_new("0KB/S");
    gtk_widget_set_name(wifi->wifi_label, "wifi-label");
    gtk_box_pack_start(GTK_BOX(wifi_hbox), wifi->wifi_label, FALSE, FALSE, 0);
    
    // Initialize values
    wifi->signal_strength = 1;
    strcpy(wifi->bandwidth_text, "0KB/S");
    wifi->tooltip_update_timer = 0;
    wifi->tooltip_active = FALSE;
    
    // Connect click handler
    g_signal_connect(wifi->wifi_container, "clicked", G_CALLBACK(on_wifi_clicked), wifi);
    
    // Connect hover handlers for tooltip updates
    g_signal_connect(wifi->wifi_container, "enter-notify-event", G_CALLBACK(on_wifi_hover_enter), wifi);
    g_signal_connect(wifi->wifi_container, "leave-notify-event", G_CALLBACK(on_wifi_hover_leave), wifi);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(wifi->wifi_container, "WiFi Information\nLoading...");
    
    return wifi;
}

// Cleanup function for WiFi module
void cleanup_wifi_module(WiFiModule *wifi) {
    if (!wifi) return;
    if (wifi->wifi_update_timer > 0) {
        g_source_remove(wifi->wifi_update_timer);
    }
    if (wifi->tooltip_update_timer > 0) {
        g_source_remove(wifi->tooltip_update_timer);
    }
    g_free(wifi);
}

// Helper function to get the container widget
GtkWidget* wifi_module_get_container(WiFiModule* wifi) {
    if (!wifi) return NULL;
    return wifi->wifi_container;
}

// Apply WiFi module CSS styling
void apply_wifi_module_css(GtkCssProvider *provider) {
    const char *wifi_css = 
        "#wifi-container {"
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
        "#wifi-container:hover {"
        "    background-color: rgba(254, 208, 244, 0.8);"
        "    background: rgba(254, 208, 244, 0.8);"
        "    border: none;"
        "    box-shadow: 0 4px 8px rgba(0, 0, 0, 0.1);"
        "    border-radius: 21px;"
        "    transform: scale(1.05);"
        "}"
        "#wifi-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 2px 4px rgba(0, 0, 0, 0.2);"
        "    border-radius: 20px;"
        "    transform: scale(0.98);"
        "}"
        "#wifi-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#wifi-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    text-shadow: 1px 1px 2px #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: 4px;"
        "}";
    
    gtk_css_provider_load_from_data(provider, wifi_css, -1, NULL);
}
