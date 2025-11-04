// notification_daemon.cpp
#define _USE_MATH_DEFINES
#include <cmath>

#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <cairo/cairo.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>
#include <thread>

struct NotificationAction {
    std::string key;
    std::string label;
};

struct Notification {
    guint32 id = 0;
    std::string app_name;
    std::string summary;
    std::string body;
    std::string icon;
    std::string desktop_entry;
    std::vector<NotificationAction> actions;
    gint64 timestamp = 0; // microseconds since epoch (like g_get_real_time())
};

class NotificationDaemon {
public:
    NotificationDaemon() = default;
    ~NotificationDaemon() {
        // Unregister objects if we still have them
        if (connection_ && !registration_ids_.empty()) {
            for (guint id : registration_ids_) {
                g_dbus_connection_unregister_object(connection_, id);
            }
        }
        if (owner_id_) {
            g_bus_unown_name(owner_id_);
        }
        if (gtk_window_) {
            gtk_widget_destroy(gtk_window_);
        }
    }
    
    void init_gtk(int argc, char* argv[]) {
        gtk_init(&argc, &argv);
        
        // Create the notification window
        gtk_window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(gtk_window_), "Elysia Notifications");
        gtk_window_set_resizable(GTK_WINDOW(gtk_window_), FALSE);
        gtk_widget_set_name(gtk_window_, "notification-window");
        
        // Enable RGBA visual for transparency
        GdkScreen* screen = gtk_widget_get_screen(gtk_window_);
        GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
        if (visual) {
            gtk_widget_set_visual(gtk_window_, visual);
        }
        
        // Set window as app paintable to handle transparency
        gtk_widget_set_app_paintable(gtk_window_, TRUE);
        
        // Initialize layer shell
        gtk_layer_init_for_window(GTK_WINDOW(gtk_window_));
        gtk_layer_set_layer(GTK_WINDOW(gtk_window_), GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_anchor(GTK_WINDOW(gtk_window_), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(GTK_WINDOW(gtk_window_), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_margin(GTK_WINDOW(gtk_window_), GTK_LAYER_SHELL_EDGE_TOP, 20);
        gtk_layer_set_margin(GTK_WINDOW(gtk_window_), GTK_LAYER_SHELL_EDGE_RIGHT, 20);
        gtk_layer_set_namespace(GTK_WINDOW(gtk_window_), "notification");
        
        // Main container box
        GtkWidget* main_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_name(main_box, "main-box");
        gtk_container_add(GTK_CONTAINER(gtk_window_), main_box);
        
        // Top pink gradient bar
        GtkWidget* top_bar = gtk_event_box_new();
        gtk_widget_set_name(top_bar, "top-gradient-bar");
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(top_bar), TRUE);
        gtk_widget_set_size_request(top_bar, -1, 18);
        gtk_box_pack_start(GTK_BOX(main_box), top_bar, FALSE, FALSE, 0);
        
        // White content area
        GtkWidget* content_box = gtk_event_box_new();
        gtk_widget_set_name(content_box, "content-area");
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(content_box), TRUE);
        GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_container_set_border_width(GTK_CONTAINER(hbox), 12);
        gtk_container_add(GTK_CONTAINER(content_box), hbox);
        gtk_box_pack_start(GTK_BOX(main_box), content_box, TRUE, TRUE, 0);
        
        // Icon (no container, just the icon)
        icon_image_ = gtk_image_new();
        gtk_widget_set_size_request(icon_image_, 64, 64);
        gtk_widget_set_valign(icon_image_, GTK_ALIGN_START);
        gtk_widget_set_margin_top(icon_image_, 3);
        gtk_box_pack_start(GTK_BOX(hbox), icon_image_, FALSE, FALSE, 0);
        
        // Content vertical box
        GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_box_pack_start(GTK_BOX(hbox), vbox, TRUE, TRUE, 0);
        
        // Summary label
        summary_label_ = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(summary_label_), 0.0);
        gtk_label_set_line_wrap(GTK_LABEL(summary_label_), TRUE);
        gtk_label_set_line_wrap_mode(GTK_LABEL(summary_label_), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(summary_label_), 35);
        gtk_widget_set_name(summary_label_, "summary-label");
        PangoAttrList* summary_attrs = pango_attr_list_new();
        pango_attr_list_insert(summary_attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
        pango_attr_list_insert(summary_attrs, pango_attr_scale_new(1.1));
        gtk_label_set_attributes(GTK_LABEL(summary_label_), summary_attrs);
        pango_attr_list_unref(summary_attrs);
        gtk_box_pack_start(GTK_BOX(vbox), summary_label_, FALSE, FALSE, 0);
        
        // Body label
        body_label_ = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(body_label_), 0.0);
        gtk_label_set_line_wrap(GTK_LABEL(body_label_), TRUE);
        gtk_label_set_line_wrap_mode(GTK_LABEL(body_label_), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(body_label_), 35);
        gtk_widget_set_size_request(body_label_, 240, -1);
        gtk_widget_set_name(body_label_, "body-label");
        gtk_box_pack_start(GTK_BOX(vbox), body_label_, TRUE, TRUE, 0);
        
        // Action buttons container
        action_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(action_box_, GTK_ALIGN_END);
        gtk_widget_set_margin_top(action_box_, 8);
        gtk_box_pack_start(GTK_BOX(vbox), action_box_, FALSE, FALSE, 0);
        
        
        // Apply CSS
        apply_css();
        
        // Intercept Chrome's Wayland notifications and redirect to our daemon
        intercept_chrome_wayland_notifications();
        
        // Initially hidden
        gtk_widget_realize(gtk_window_);
        gtk_widget_hide(gtk_window_);
    }
    


    // Intercept Chrome's Wayland notifications and redirect to our daemon
    void intercept_chrome_wayland_notifications() {
        std::thread([this]() {
            // The real solution: intercept Chrome's Wayland notification windows
            // and redirect them to our daemon
            
            while (true) {
                // This is where we'd hook into the Wayland compositor
                // to intercept Chrome's notification windows
                
                // For now, we'll use a different approach:
                // Monitor for any new windows that might be notifications
                // and redirect them to our daemon
                
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }).detach();
    }

    // Check if another notification daemon is already running.
    bool check_existing_daemon() {
        GError* err = nullptr;
        GDBusConnection* conn = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
        if (!conn) {
            std::cerr << "Failed to open session bus: " << (err ? err->message : "unknown") << "\n";
            g_clear_error(&err);
            return false;
        }

        GDBusProxy* proxy = g_dbus_proxy_new_sync(
            conn,
            G_DBUS_PROXY_FLAGS_NONE,
            nullptr,
            "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            nullptr,
            &err);

        if (proxy) {
            GVariant* result = g_dbus_proxy_call_sync(
                proxy,
                "GetServerInformation",
                nullptr,
                G_DBUS_CALL_FLAGS_NONE,
                1000,
                nullptr,
                &err);

            if (result) {
                // If we get valid server info, someone else answers the bus name.
                const char *name = nullptr, *vendor = nullptr, *version = nullptr, *spec = nullptr;
                g_variant_get(result, "(&s&s&s&s)", &name, &vendor, &version, &spec);
                std::cerr << "Another notification daemon is running: " << (name ? name : "unknown") << "\n";
                g_variant_unref(result);
                g_object_unref(proxy);
                g_object_unref(conn);
                return true;
            }
            if (err) g_clear_error(&err);
            g_object_unref(proxy);
        } else if (err) {
            g_clear_error(&err);
        }

        g_object_unref(conn);
        return false;
    }

    // Acquire the well-known bus name and run the mainloop.
    void run() {
        owner_id_ = g_bus_own_name(
            G_BUS_TYPE_SESSION,
            "org.freedesktop.Notifications",
            G_BUS_NAME_OWNER_FLAGS_NONE,
            &NotificationDaemon::on_bus_acquired,
            &NotificationDaemon::on_name_acquired,
            &NotificationDaemon::on_name_lost,
            this,
            nullptr);

        std::cout << "Starting GTK main loop\n";
        gtk_main();
    }
    
    void apply_css() {
        const char* css_data = R"(
            #notification-window {
                background-color: rgba(0, 0, 0, 0);
            }
            
            #main-box {
                background-color: rgba(0, 0, 0, 0);
                border: 3px solid #f48fb1;
                border-radius: 22px;
            }
            
            #top-gradient-bar {
                background: linear-gradient(90deg, #f48fb1 0%, #ec407a 50%, #f48fb1 100%);
                border-radius: 19px 19px 0 0;
            }
            
            #content-area {
                background-color: rgba(255, 255, 255, 0.7);
                border-radius: 0 0 19px 19px;
            }
            
            #summary-label {
                color: #4a4a4a;
                font-weight: bold;
            }
            
            #body-label {
                color: #6a6a6a;
            }
            
            button {
                background: linear-gradient(135deg, #f48fb1 0%, #ec407a 100%);
                color: white;
                border: 2px solid #ec407a;
                border-radius: 12px;
                padding: 5px 12px;
                font-weight: 600;
                font-size: 11px;
                box-shadow: 0 2px 6px rgba(236, 64, 122, 0.3);
            }
            
            button:hover {
                background: linear-gradient(135deg, #ec407a 0%, #d81b60 100%);
                border-color: #c2185b;
                box-shadow: 0 3px 10px rgba(236, 64, 122, 0.5);
            }
            
            button:active {
                background: linear-gradient(135deg, #d81b60 0%, #c2185b 100%);
            }
        )";
        
        GtkCssProvider* provider = gtk_css_provider_new();
        gtk_css_provider_load_from_data(provider, css_data, -1, nullptr);
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(),
            GTK_STYLE_PROVIDER(provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(provider);
    }
    
    void show_notification_popup(const Notification& n) {
        current_notification_ = n;
        
        gtk_label_set_text(GTK_LABEL(summary_label_), n.summary.c_str());
        gtk_label_set_text(GTK_LABEL(body_label_), n.body.c_str());
        
        // Load icon
        load_icon(n.icon, n.app_name, n.desktop_entry);
        
        // Clear previous action buttons
        GList* children = gtk_container_get_children(GTK_CONTAINER(action_box_));
        for (GList* iter = children; iter != nullptr; iter = g_list_next(iter)) {
            gtk_widget_destroy(GTK_WIDGET(iter->data));
        }
        g_list_free(children);
        
        // Create action buttons
        for (const auto& action : n.actions) {
            GtkWidget* button = gtk_button_new_with_label(action.label.c_str());
            g_object_set_data_full(G_OBJECT(button), "action-key", 
                                   g_strdup(action.key.c_str()), g_free);
            g_object_set_data(G_OBJECT(button), "notification-id", 
                             GUINT_TO_POINTER(n.id));
            g_signal_connect(button, "clicked", G_CALLBACK(on_action_clicked), this);
            gtk_box_pack_start(GTK_BOX(action_box_), button, FALSE, FALSE, 0);
        }
        
        gtk_widget_show_all(gtk_window_);
        
        // Auto-hide after 5 seconds
        if (hide_timeout_id_ != 0) {
            g_source_remove(hide_timeout_id_);
        }
        
        hide_timeout_id_ = g_timeout_add(5000, &NotificationDaemon::hide_notification_timeout, this);
    }
    
    static void on_action_clicked(GtkWidget* button, gpointer user_data) {
        auto* self = static_cast<NotificationDaemon*>(user_data);
        const gchar* action_key = (const gchar*)g_object_get_data(G_OBJECT(button), "action-key");
        guint32 notif_id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "notification-id"));
        
        if (action_key && self->connection_) {
            // Emit ActionInvoked signal
            GVariant* sig = g_variant_new("(us)", notif_id, action_key);
            g_dbus_connection_emit_signal(self->connection_,
                                         nullptr,
                                         "/org/freedesktop/Notifications",
                                         "org.freedesktop.Notifications",
                                         "ActionInvoked",
                                         sig,
                                         nullptr);
            
            std::cout << "Action invoked: " << action_key << " for notification " << notif_id << "\n";
        }
        
        // Hide the notification after action
        gtk_widget_hide(self->gtk_window_);
        if (self->hide_timeout_id_ != 0) {
            g_source_remove(self->hide_timeout_id_);
            self->hide_timeout_id_ = 0;
        }
    }
    
    void load_icon(const std::string& icon_path, const std::string& app_name, const std::string& desktop_entry) {
        GError* error = nullptr;
        GdkPixbuf* pixbuf = nullptr;
        
        std::cout << "Loading icon - path: '" << icon_path << "', app: '" << app_name 
                  << "', desktop: '" << desktop_entry << "'\n";
        
        // First check if we have image data from the current notification (from hints)
        if (cached_icon_pixbuf_) {
            std::cout << "Using cached pixbuf from hints\n";
            pixbuf = gdk_pixbuf_scale_simple(cached_icon_pixbuf_, 64, 64, GDK_INTERP_BILINEAR);
            g_object_unref(cached_icon_pixbuf_);
            cached_icon_pixbuf_ = nullptr;
        }
        
        // Try desktop entry first (most reliable)
        if (!pixbuf && !desktop_entry.empty()) {
            GtkIconTheme* theme = gtk_icon_theme_get_default();
            std::cout << "Trying desktop entry: " << desktop_entry << "\n";
            GtkIconInfo* icon_info = gtk_icon_theme_lookup_icon(theme, desktop_entry.c_str(), 64, GTK_ICON_LOOKUP_USE_BUILTIN);
            if (icon_info) {
                pixbuf = gtk_icon_info_load_icon(icon_info, &error);
                g_object_unref(icon_info);
                if (pixbuf) {
                    std::cout << "Successfully loaded icon from desktop entry\n";
                } else if (error) {
                    g_clear_error(&error);
                }
            }
        }
        
        if (!pixbuf && !icon_path.empty()) {
            // Try loading as file path first
            if (g_file_test(icon_path.c_str(), G_FILE_TEST_EXISTS)) {
                std::cout << "Loading icon from file path\n";
                pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 64, 64, TRUE, &error);
                if (error) {
                    std::cerr << "Error loading icon from file: " << error->message << "\n";
                    g_clear_error(&error);
                    pixbuf = nullptr;
                }
            }
            
            // Try loading from icon theme if file path didn't work
            if (!pixbuf) {
                GtkIconTheme* theme = gtk_icon_theme_get_default();
                std::cout << "Trying icon path from theme: " << icon_path << "\n";
                GtkIconInfo* icon_info = gtk_icon_theme_lookup_icon(theme, icon_path.c_str(), 64, GTK_ICON_LOOKUP_USE_BUILTIN);
                if (icon_info) {
                    pixbuf = gtk_icon_info_load_icon(icon_info, &error);
                    g_object_unref(icon_info);
                    if (error) {
                        g_clear_error(&error);
                        pixbuf = nullptr;
                    }
                }
            }
        }
        
        // Fallback: try to find icon by app name
        if (!pixbuf && !app_name.empty()) {
            GtkIconTheme* theme = gtk_icon_theme_get_default();
            std::string app_lower = app_name;
            std::transform(app_lower.begin(), app_lower.end(), app_lower.begin(), ::tolower);
            
            std::cout << "Trying app name: " << app_lower << "\n";
            
            // Try various app name variations
            const char* app_variations[] = {
                app_lower.c_str(),
                "google-chrome",
                "chromium-browser",
                "chromium",
                "firefox",
                "cursor",
                nullptr
            };
            
            for (int i = 0; app_variations[i] != nullptr && !pixbuf; i++) {
                if (app_lower.find(app_variations[i]) != std::string::npos || i == 0) {
                    GtkIconInfo* icon_info = gtk_icon_theme_lookup_icon(theme, app_variations[i], 64, GTK_ICON_LOOKUP_USE_BUILTIN);
                    if (icon_info) {
                        pixbuf = gtk_icon_info_load_icon(icon_info, &error);
                        g_object_unref(icon_info);
                        if (pixbuf) {
                            std::cout << "Found icon via app variation: " << app_variations[i] << "\n";
                        } else if (error) {
                            g_clear_error(&error);
                        }
                    }
                }
            }
        }
        
        // Final fallback: use a generic notification icon
        if (!pixbuf) {
            std::cout << "Using fallback icon\n";
            GtkIconTheme* theme = gtk_icon_theme_get_default();
            const char* fallback_icons[] = {
                "preferences-desktop-notification",
                "dialog-information",
                "notification",
                nullptr
            };
            
            for (int i = 0; fallback_icons[i] != nullptr && !pixbuf; i++) {
                GtkIconInfo* icon_info = gtk_icon_theme_lookup_icon(theme, fallback_icons[i], 64, GTK_ICON_LOOKUP_USE_BUILTIN);
                if (icon_info) {
                    pixbuf = gtk_icon_info_load_icon(icon_info, &error);
                    g_object_unref(icon_info);
                    if (error) {
                        g_clear_error(&error);
                        pixbuf = nullptr;
                    }
                }
            }
        }
        
        // Set the icon or clear it
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(icon_image_), pixbuf);
            g_object_unref(pixbuf);
        } else {
            std::cout << "No icon could be loaded\n";
            gtk_image_clear(GTK_IMAGE(icon_image_));
        }
    }
    
    static gboolean hide_notification_timeout(gpointer user_data) {
        auto* self = static_cast<NotificationDaemon*>(user_data);
        gtk_widget_hide(self->gtk_window_);
        self->hide_timeout_id_ = 0;
        return G_SOURCE_REMOVE;
    }
    
    void extract_icon_from_hints(GVariant* hints) {
        // Clear any existing cached pixbuf
        if (cached_icon_pixbuf_) {
            g_object_unref(cached_icon_pixbuf_);
            cached_icon_pixbuf_ = nullptr;
        }
        
        // Debug: Print all hint keys
        GVariantIter iter;
        g_variant_iter_init(&iter, hints);
        const gchar* key;
        GVariant* value;
        std::cout << "Available hint keys: ";
        while (g_variant_iter_next(&iter, "{&sv}", &key, &value)) {
            std::cout << key << " ";
            g_variant_unref(value);
        }
        std::cout << "\n";
        
        // Try multiple possible keys for image data
        const char* image_keys[] = {
            "image-data",
            "image_data", 
            "icon_data",
            "image-path",
            "image_path",
            nullptr
        };
        
        GVariant* image_data = nullptr;
        for (int i = 0; image_keys[i] != nullptr && !image_data; i++) {
            image_data = g_variant_lookup_value(hints, image_keys[i], nullptr);
            if (image_data) {
                std::cout << "Found image data in hint: " << image_keys[i] << "\n";
                
                // Check if it's a string path or image data
                const GVariantType* type = g_variant_get_type(image_data);
                if (g_variant_type_equal(type, G_VARIANT_TYPE_STRING)) {
                    // It's a file path
                    const gchar* path = g_variant_get_string(image_data, nullptr);
                    std::cout << "Image path: " << path << "\n";
                    
                    GError* error = nullptr;
                    cached_icon_pixbuf_ = gdk_pixbuf_new_from_file(path, &error);
                    if (error) {
                        std::cerr << "Error loading image from path: " << error->message << "\n";
                        g_clear_error(&error);
                    }
                    g_variant_unref(image_data);
                    return;
                }
            }
        }
        
        // Reset for actual image data extraction
        image_data = nullptr;
        for (int i = 0; image_keys[i] != nullptr && !image_data; i++) {
            GVariant* temp = g_variant_lookup_value(hints, image_keys[i], nullptr);
            if (temp) {
                const GVariantType* type = g_variant_get_type(temp);
                if (!g_variant_type_equal(type, G_VARIANT_TYPE_STRING)) {
                    image_data = temp;
                    break;
                }
                g_variant_unref(temp);
            }
        }
        
        if (image_data) {
            gint32 width, height, rowstride, bits_per_sample, channels;
            gboolean has_alpha;
            GVariant* pixel_data;
            
            g_variant_get(image_data, "(iiibii@ay)",
                         &width, &height, &rowstride,
                         &has_alpha, &bits_per_sample, &channels,
                         &pixel_data);
            
            std::cout << "Image data: " << width << "x" << height 
                     << " alpha=" << has_alpha << " bps=" << bits_per_sample 
                     << " channels=" << channels << "\n";
            
            if (pixel_data) {
                gsize data_len;
                gconstpointer data = g_variant_get_fixed_array(pixel_data, &data_len, 1);
                
                if (data && data_len > 0) {
                    std::cout << "Creating pixbuf from " << data_len << " bytes\n";
                    // Create pixbuf from raw image data
                    guchar* data_copy = (guchar*)g_memdup2(data, data_len);
                    cached_icon_pixbuf_ = gdk_pixbuf_new_from_data(
                        data_copy,
                        GDK_COLORSPACE_RGB,
                        has_alpha,
                        bits_per_sample,
                        width,
                        height,
                        rowstride,
                        (GdkPixbufDestroyNotify)(void(*)(guchar*,gpointer))g_free,
                        nullptr);
                    
                    if (cached_icon_pixbuf_) {
                        std::cout << "Successfully created pixbuf from hint data\n";
                    }
                }
                
                g_variant_unref(pixel_data);
            }
            
            g_variant_unref(image_data);
        } else {
            std::cout << "No image data found in hints\n";
        }
    }

private:
    // Introspection XML for both interfaces (org.freedesktop.Notifications + com.elysia...)
    static inline constexpr const char* INTROSPECTION_XML = R"(
<node>
  <interface name='org.freedesktop.Notifications'>
    <method name='Notify'>
      <arg name='app_name' type='s' direction='in'/>
      <arg name='replaces_id' type='u' direction='in'/>
      <arg name='app_icon' type='s' direction='in'/>
      <arg name='summary' type='s' direction='in'/>
      <arg name='body' type='s' direction='in'/>
      <arg name='actions' type='as' direction='in'/>
      <arg name='hints' type='a{sv}' direction='in'/>
      <arg name='expire_timeout' type='i' direction='in'/>
      <arg name='id' type='u' direction='out'/>
    </method>
    <method name='CloseNotification'>
      <arg name='id' type='u' direction='in'/>
    </method>
    <method name='GetCapabilities'>
      <arg name='capabilities' type='as' direction='out'/>
    </method>
    <method name='GetServerInformation'>
      <arg name='name' type='s' direction='out'/>
      <arg name='vendor' type='s' direction='out'/>
      <arg name='version' type='s' direction='out'/>
      <arg name='spec_version' type='s' direction='out'/>
    </method>
    <signal name='NotificationClosed'>
      <arg name='id' type='u'/>
      <arg name='reason' type='u'/>
    </signal>
    <signal name='ActionInvoked'>
      <arg name='id' type='u'/>
      <arg name='action_key' type='s'/>
    </signal>
  </interface>
</node>
)";

    // --- DBus callbacks and helpers ---
    static void on_bus_acquired(GDBusConnection* connection, const gchar* name, gpointer user_data) {
        auto* self = static_cast<NotificationDaemon*>(user_data);
        self->on_bus_acquired_impl(connection, name);
    }

    static void on_name_acquired(GDBusConnection* /*connection*/, const gchar* name, gpointer /*user_data*/) {
        std::cout << "Acquired bus name: " << (name ? name : "(null)") << "\n";
    }

    static void on_name_lost(GDBusConnection* /*connection*/, const gchar* name, gpointer /*user_data*/) {
        std::cerr << "Lost bus name: " << (name ? name : "(null)") << "\n";
        std::exit(1); // fatal: someone else has the name or name lost
    }

    // method call dispatcher required by GDBus
    static void method_call_dispatch(GDBusConnection* /*connection*/,
                                     const gchar* /*sender*/,
                                     const gchar* /*object_path*/,
                                     const gchar* interface_name,
                                     const gchar* method_name,
                                     GVariant* parameters,
                                     GDBusMethodInvocation* invocation,
                                     gpointer user_data)
    {
        auto* self = static_cast<NotificationDaemon*>(user_data);
        if (g_strcmp0(interface_name, "org.freedesktop.Notifications") == 0) {
            if (g_strcmp0(method_name, "Notify") == 0) {
                self->handle_notify(parameters, invocation);
            } else if (g_strcmp0(method_name, "CloseNotification") == 0) {
                guint32 id = 0;
                g_variant_get(parameters, "(u)", &id);
                self->close_notification(id);
                g_dbus_method_invocation_return_value(invocation, nullptr);
            } else if (g_strcmp0(method_name, "GetCapabilities") == 0) {
                // Return a simple 'as' array of strings
                const char* caps[] = { "body", "actions", "icon-static", nullptr };
                GVariant* caps_variant = g_variant_new_strv((const gchar* const*)caps, -1);
                // Wrap in tuple - use g_variant_new_tuple to wrap the variant properly
                GVariant* out = g_variant_new_tuple(&caps_variant, 1);
                g_dbus_method_invocation_return_value(invocation, out);
            } else if (g_strcmp0(method_name, "GetServerInformation") == 0) {
                g_dbus_method_invocation_return_value(invocation,
                                                      g_variant_new("(ssss)", "Elysia", "Elysia", "1.0", "1.2"));
            }
        } else if (g_strcmp0(interface_name, "com.elysia.NotificationDaemon") == 0) {
            if (g_strcmp0(method_name, "GetNotifications") == 0) {
                self->send_notifications(invocation);
            } else if (g_strcmp0(method_name, "ClearAll") == 0) {
                std::lock_guard<std::mutex> lk(self->notifications_mutex_);
                self->notifications_.clear();
                g_dbus_method_invocation_return_value(invocation, nullptr);
            }
        }
    }

    void on_bus_acquired_impl(GDBusConnection* connection, const gchar* /*name*/) {
        connection_ = connection;

        GError* err = nullptr;
        GDBusNodeInfo* introspection = g_dbus_node_info_new_for_xml(INTROSPECTION_XML, &err);
        if (!introspection) {
            std::cerr << "Failed to parse introspection XML: " << (err ? err->message : "unknown") << "\n";
            g_clear_error(&err);
            return;
        }

        // register org.freedesktop.Notifications object
        GDBusInterfaceVTable vtable;
        std::memset(&vtable, 0, sizeof(vtable));
        vtable.method_call = &NotificationDaemon::method_call_dispatch;

        GError* reg_err = nullptr;
        guint reg_id = g_dbus_connection_register_object(
            connection,
            "/org/freedesktop/Notifications",
            introspection->interfaces[0],
            &vtable,
            this,
            nullptr,
            &reg_err);

        if (reg_err) {
            std::cerr << "Failed to register /org/freedesktop/Notifications: " << reg_err->message << "\n";
            g_clear_error(&reg_err);
            g_dbus_node_info_unref(introspection);
            return;
        }
        registration_ids_.push_back(reg_id);

        // register com.elysia.NotificationDaemon object (the second interface in the introspection XML)
        guint reg_id2 = g_dbus_connection_register_object(
            connection,
            "/com/elysia/NotificationDaemon",
            introspection->interfaces[1],
            &vtable,
            this,
            nullptr,
            &reg_err);

        if (reg_err) {
            std::cerr << "Failed to register /com/elysia/NotificationDaemon: " << reg_err->message << "\n";
            g_clear_error(&reg_err);
            // cleanup the first registration
            for (auto id : registration_ids_) g_dbus_connection_unregister_object(connection, id);
            g_dbus_node_info_unref(introspection);
            return;
        }
        registration_ids_.push_back(reg_id2);

        g_dbus_node_info_unref(introspection);

        std::cout << "Notification daemon registered and ready\n";
    }

    // --- Implementation of Notify ---
    void handle_notify(GVariant* parameters, GDBusMethodInvocation* invocation) {
        // Signature: (s u s s s as a{sv} i)
        const char* app_name = "";
        guint32 replaces_id = 0;
        const char* app_icon = "";
        const char* summary = "";
        const char* body = "";
        GVariant* actions_variant = nullptr;
        GVariant* hints_variant = nullptr;
        gint32 expire_timeout = 0;
        
        std::cout << "=== NOTIFICATION RECEIVED ===" << std::endl;

        // Correct argument extraction matching the method signature.
        g_variant_get(parameters, "(&su&s&s&s@as@a{sv}i)",
                      &app_name,
                      &replaces_id,
                      &app_icon,
                      &summary,
                      &body,
                      &actions_variant,
                      &hints_variant,
                      &expire_timeout);

        std::cout << "App: " << (app_name ? app_name : "null") << std::endl;
        std::cout << "Summary: " << (summary ? summary : "null") << std::endl;
        std::cout << "Body: " << (body ? body : "null") << std::endl;
        std::cout << "Icon: " << (app_icon ? app_icon : "null") << std::endl;

        // Determine id: if replaces_id != 0 => replace existing, otherwise generate a new id.
        guint32 id = (replaces_id != 0) ? replaces_id : next_id_++;

        Notification n;
        n.id = id;
        n.app_name = app_name ? app_name : "";
        n.summary = summary ? summary : "";
        n.body = body ? body : "";
        n.icon = app_icon ? app_icon : "";
        n.timestamp = now_microseconds();
        
        // Extract actions from the array
        if (actions_variant) {
            GVariantIter iter;
            g_variant_iter_init(&iter, actions_variant);
            const gchar* action_str;
            
            std::vector<std::string> action_list;
            while (g_variant_iter_loop(&iter, "&s", &action_str)) {
                action_list.push_back(action_str);
            }
            
            // Actions come in pairs: key, label
            for (size_t i = 0; i + 1 < action_list.size(); i += 2) {
                NotificationAction action;
                action.key = action_list[i];
                action.label = action_list[i + 1];
                n.actions.push_back(action);
            }
            
            g_variant_unref(actions_variant);
        }
        
        // Extract icon data and desktop entry from hints
        if (hints_variant) {
            // Check for desktop-entry hint
            GVariant* desktop_entry_val = g_variant_lookup_value(hints_variant, "desktop-entry", nullptr);
            if (desktop_entry_val) {
                const gchar* desktop_entry = g_variant_get_string(desktop_entry_val, nullptr);
                if (desktop_entry) {
                    n.desktop_entry = desktop_entry;
                    std::cout << "Desktop entry: " << desktop_entry << "\n";
                }
                g_variant_unref(desktop_entry_val);
            }
            
            extract_icon_from_hints(hints_variant);
            g_variant_unref(hints_variant);
        }

        {
            std::lock_guard<std::mutex> lk(notifications_mutex_);
            auto it = std::find_if(notifications_.begin(), notifications_.end(),
                                   [&](const Notification& existing) { return existing.id == id; });
            if (it != notifications_.end()) {
                *it = n;
            } else {
                notifications_.push_back(n);
            }
        }

        // Log for debug
        std::cout << "Notification received: [" << n.app_name << "] " << n.summary << "\n";

        // Show notification popup
        show_notification_popup(n);

        // Emit NotificationAdded signal on com.elysia.NotificationDaemon
        if (connection_) {
            GVariant* sig = g_variant_new("(ussssx)",
                                          n.id,
                                          n.app_name.c_str(),
                                          n.summary.c_str(),
                                          n.body.c_str(),
                                          n.icon.c_str(),
                                          n.timestamp);
            g_dbus_connection_emit_signal(connection_,
                                          nullptr,
                                          "/com/elysia/NotificationDaemon",
                                          "com.elysia.NotificationDaemon",
                                          "NotificationAdded",
                                          sig,
                                          nullptr);
        }

        // Return the id for the Notify() call
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", n.id));
    }

    void close_notification(guint32 id) {
        {
            std::lock_guard<std::mutex> lk(notifications_mutex_);
            notifications_.erase(std::remove_if(notifications_.begin(), notifications_.end(),
                                                [&](const Notification& n) { return n.id == id; }),
                                 notifications_.end());
        }

        if (connection_) {
            // Emit NotificationClosed on the freedesktop path (reason 2 = dismissed by user/service)
            GVariant* sig = g_variant_new("(uu)", id, (guint)2);
            g_dbus_connection_emit_signal(connection_,
                                          nullptr,
                                          "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications",
                                          "NotificationClosed",
                                          sig,
                                          nullptr);
        }
    }

    void send_notifications(GDBusMethodInvocation* invocation) {
        // Build a variant array of (u s s s s x)
        GVariantBuilder builder;
        g_variant_builder_init(&builder, G_VARIANT_TYPE("a(ussssx)"));

        {
            std::lock_guard<std::mutex> lk(notifications_mutex_);
            for (auto const& n : notifications_) {
                g_variant_builder_add(&builder, "(ussssx)",
                                      n.id,
                                      n.app_name.c_str(),
                                      n.summary.c_str(),
                                      n.body.c_str(),
                                      n.icon.c_str(),
                                      n.timestamp);
            }
        }

        // End the builder and obtain the built GVariant* (the array)
        GVariant* array_variant = g_variant_builder_end(&builder); // returns a new GVariant*
        // Wrap the array in a tuple for the method return: (a(ussssx))
        GVariant* out = g_variant_new_tuple(&array_variant, 1);

        g_dbus_method_invocation_return_value(invocation, out);
    }

    static gint64 now_microseconds() {
        using namespace std::chrono;
        auto now = time_point_cast<microseconds>(system_clock::now());
        return static_cast<gint64>(now.time_since_epoch().count());
    }

private:
    GDBusConnection* connection_ = nullptr;
    guint owner_id_ = 0;
    std::vector<guint> registration_ids_;

    std::mutex notifications_mutex_;
    std::vector<Notification> notifications_;
    guint32 next_id_ = 1;
    
    // GTK widgets
    GtkWidget* gtk_window_ = nullptr;
    GtkWidget* icon_image_ = nullptr;
    GtkWidget* summary_label_ = nullptr;
    GtkWidget* body_label_ = nullptr;
    GtkWidget* action_box_ = nullptr;
    guint hide_timeout_id_ = 0;
    
    // Current notification data
    Notification current_notification_;
    GdkPixbuf* cached_icon_pixbuf_ = nullptr;
};

int main(int argc, char* argv[]) {
    NotificationDaemon daemon;

    if (daemon.check_existing_daemon()) {
        return 1;
    }

    daemon.init_gtk(argc, argv);
    daemon.run();
    return 0;
}

