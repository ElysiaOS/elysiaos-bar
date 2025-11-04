// SNI (StatusNotifierItem) Watcher Implementation in C using GDBus
// Compile with: gcc -o sni-watch sni-watch.c `pkg-config --cflags --libs gio-2.0`

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

// DBus interface XML
static const gchar introspection_xml[] =
    "<node>"
    "  <interface name='org.kde.StatusNotifierWatcher'>"
    "    <method name='RegisterStatusNotifierItem'>"
    "      <arg type='s' name='service' direction='in'/>"
    "    </method>"
    "    <method name='RegisterStatusNotifierHost'>"
    "      <arg type='s' name='service' direction='in'/>"
    "    </method>"
    "    <signal name='StatusNotifierItemRegistered'>"
    "      <arg type='s' name='service'/>"
    "    </signal>"
    "    <signal name='StatusNotifierItemUnregistered'>"
    "      <arg type='s' name='service'/>"
    "    </signal>"
    "    <signal name='StatusNotifierHostRegistered'/>"
    "    <signal name='StatusNotifierHostUnregistered'/>"
    "    <property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "    <property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "    <property name='ProtocolVersion' type='i' access='read'/>"
    "  </interface>"
    "</node>";

typedef struct {
    GDBusConnection *connection;
    GDBusNodeInfo *introspection_data;
    guint registration_id;
    guint owner_id;
    GHashTable *items;  // service -> gboolean
    GHashTable *service_watchers;  // service -> watch_id
    gboolean host_registered;
    GMainLoop *loop;
} SNIWatcher;

static SNIWatcher *global_watcher = NULL;

// Forward declarations
static void on_name_vanished(GDBusConnection *connection, const gchar *name, gpointer user_data);
static void emit_item_unregistered(SNIWatcher *watcher, const gchar *service);
static void watch_service(SNIWatcher *watcher, const gchar *service);

// Signal handler for graceful shutdown
static void signal_handler(int signum) {
    g_print("Received signal %d - shutting down\n", signum);
    if (global_watcher && global_watcher->loop) {
        g_main_loop_quit(global_watcher->loop);
    }
}

// Helper to get all registered items as a GVariant
static GVariant *get_registered_items_variant(SNIWatcher *watcher) {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
    
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, watcher->items);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        g_variant_builder_add(&builder, "s", (const gchar *)key);
    }
    
    return g_variant_builder_end(&builder);
}

// Method call handler
static void handle_method_call(GDBusConnection *connection,
                               const gchar *sender,
                               const gchar *object_path,
                               const gchar *interface_name,
                               const gchar *method_name,
                               GVariant *parameters,
                               GDBusMethodInvocation *invocation,
                               gpointer user_data) {
    SNIWatcher *watcher = (SNIWatcher *)user_data;
    
    if (g_strcmp0(method_name, "RegisterStatusNotifierItem") == 0) {
        const gchar *service = NULL;
        g_variant_get(parameters, "(&s)", &service);
        
        gchar *item_service = NULL;
        gchar *item_path = NULL;
        
        // If service starts with '/', it's an object path from the sender
        if (service && service[0] == '/') {
            item_service = g_strdup(sender);
            item_path = g_strdup_printf("%s%s", sender, service);
        } else {
            item_service = g_strdup(service);
            item_path = g_strdup(service);
        }
        
        if (g_hash_table_contains(watcher->items, item_path)) {
            g_print("Item already registered: %s\n", item_path);
            g_free(item_service);
            g_free(item_path);
            g_dbus_method_invocation_return_value(invocation, NULL);
            return;
        }
        
        g_print("Registering StatusNotifierItem: %s\n", item_path);
        if (service && service[0] == '/') {
            g_print("  Service: %s Path: %s\n", item_service, service);
        }
        
        g_hash_table_insert(watcher->items, g_strdup(item_path), GINT_TO_POINTER(TRUE));
        watch_service(watcher, item_service);
        
        // Emit signal
        GError *error = NULL;
        g_dbus_connection_emit_signal(connection,
                                      NULL,
                                      "/StatusNotifierWatcher",
                                      "org.kde.StatusNotifierWatcher",
                                      "StatusNotifierItemRegistered",
                                      g_variant_new("(s)", item_path),
                                      &error);
        if (error) {
            g_printerr("Error emitting signal: %s\n", error->message);
            g_error_free(error);
        }
        
        g_free(item_service);
        g_free(item_path);
        g_dbus_method_invocation_return_value(invocation, NULL);
        
    } else if (g_strcmp0(method_name, "RegisterStatusNotifierHost") == 0) {
        g_print("StatusNotifierHost registered: %s\n", sender);
        watcher->host_registered = TRUE;
        
        // Emit signal
        GError *error = NULL;
        g_dbus_connection_emit_signal(connection,
                                      NULL,
                                      "/StatusNotifierWatcher",
                                      "org.kde.StatusNotifierWatcher",
                                      "StatusNotifierHostRegistered",
                                      NULL,
                                      &error);
        if (error) {
            g_printerr("Error emitting signal: %s\n", error->message);
            g_error_free(error);
        }
        
        g_dbus_method_invocation_return_value(invocation, NULL);
    }
}

// Property get handler
static GVariant *handle_get_property(GDBusConnection *connection,
                                     const gchar *sender,
                                     const gchar *object_path,
                                     const gchar *interface_name,
                                     const gchar *property_name,
                                     GError **error,
                                     gpointer user_data) {
    SNIWatcher *watcher = (SNIWatcher *)user_data;
    
    if (g_strcmp0(property_name, "RegisteredStatusNotifierItems") == 0) {
        return get_registered_items_variant(watcher);
    } else if (g_strcmp0(property_name, "IsStatusNotifierHostRegistered") == 0) {
        return g_variant_new_boolean(watcher->host_registered);
    } else if (g_strcmp0(property_name, "ProtocolVersion") == 0) {
        return g_variant_new_int32(0);
    }
    
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY,
                "Unknown property: %s", property_name);
    return NULL;
}

// Service name vanished callback
static void on_name_vanished(GDBusConnection *connection,
                            const gchar *name,
                            gpointer user_data) {
    SNIWatcher *watcher = (SNIWatcher *)user_data;
    
    // Remove all items associated with this service
    GList *items_to_remove = NULL;
    GHashTableIter iter;
    gpointer key, value;
    
    g_hash_table_iter_init(&iter, watcher->items);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        const gchar *item = (const gchar *)key;
        if (g_strcmp0(item, name) == 0 || g_str_has_prefix(item, name)) {
            items_to_remove = g_list_prepend(items_to_remove, g_strdup(item));
        }
    }
    
    for (GList *l = items_to_remove; l != NULL; l = l->next) {
        const gchar *item = (const gchar *)l->data;
        g_hash_table_remove(watcher->items, item);
        g_print("StatusNotifierItem unregistered: %s\n", item);
        emit_item_unregistered(watcher, item);
        g_free(l->data);
    }
    g_list_free(items_to_remove);
}

// Watch a service for name vanishing
static void watch_service(SNIWatcher *watcher, const gchar *service) {
    if (g_hash_table_contains(watcher->service_watchers, service)) {
        return; // Already watching
    }
    
    guint watch_id = g_bus_watch_name_on_connection(
        watcher->connection,
        service,
        G_BUS_NAME_WATCHER_FLAGS_NONE,
        NULL,  // name_appeared
        on_name_vanished,
        watcher,
        NULL);
    
    g_hash_table_insert(watcher->service_watchers, g_strdup(service), GUINT_TO_POINTER(watch_id));
}

// Emit item unregistered signal
static void emit_item_unregistered(SNIWatcher *watcher, const gchar *service) {
    GError *error = NULL;
    g_dbus_connection_emit_signal(watcher->connection,
                                  NULL,
                                  "/StatusNotifierWatcher",
                                  "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierItemUnregistered",
                                  g_variant_new("(s)", service),
                                  &error);
    if (error) {
        g_printerr("Error emitting signal: %s\n", error->message);
        g_error_free(error);
    }
}

// Bus acquired callback
static void on_bus_acquired(GDBusConnection *connection,
                           const gchar *name,
                           gpointer user_data) {
    SNIWatcher *watcher = (SNIWatcher *)user_data;
    GError *error = NULL;
    
    static const GDBusInterfaceVTable interface_vtable = {
        handle_method_call,
        handle_get_property,
        NULL  // handle_set_property
    };
    
    watcher->connection = connection;
    
    watcher->registration_id = g_dbus_connection_register_object(
        connection,
        "/StatusNotifierWatcher",
        watcher->introspection_data->interfaces[0],
        &interface_vtable,
        watcher,
        NULL,
        &error);
    
    if (watcher->registration_id == 0) {
        g_printerr("Failed to register object: %s\n", error->message);
        g_error_free(error);
        g_main_loop_quit(watcher->loop);
    } else {
        g_print("StatusNotifierWatcher daemon started successfully\n");
        g_print("Service: org.kde.StatusNotifierWatcher\n");
        g_print("Object: /StatusNotifierWatcher\n");
    }
}

// Name acquired callback
static void on_name_acquired(GDBusConnection *connection,
                            const gchar *name,
                            gpointer user_data) {
    g_print("Acquired bus name: %s\n", name);
}

// Name lost callback
static void on_name_lost(GDBusConnection *connection,
                        const gchar *name,
                        gpointer user_data) {
    SNIWatcher *watcher = (SNIWatcher *)user_data;
    g_printerr("Failed to acquire bus name: %s\n", name);
    if (watcher->loop) {
        g_main_loop_quit(watcher->loop);
    }
}

// Create and initialize the watcher
SNIWatcher *sni_watcher_new(void) {
    SNIWatcher *watcher = g_new0(SNIWatcher, 1);
    
    watcher->items = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    watcher->service_watchers = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    watcher->host_registered = FALSE;
    
    GError *error = NULL;
    watcher->introspection_data = g_dbus_node_info_new_for_xml(introspection_xml, &error);
    if (!watcher->introspection_data) {
        g_printerr("Failed to parse introspection XML: %s\n", error->message);
        g_error_free(error);
        g_free(watcher);
        return NULL;
    }
    
    return watcher;
}

// Cleanup the watcher
void sni_watcher_free(SNIWatcher *watcher) {
    if (!watcher) return;
    
    if (watcher->owner_id > 0) {
        g_bus_unown_name(watcher->owner_id);
    }
    
    if (watcher->registration_id > 0) {
        g_dbus_connection_unregister_object(watcher->connection, watcher->registration_id);
    }
    
    // Unwatch all services
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, watcher->service_watchers);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        guint watch_id = GPOINTER_TO_UINT(value);
        g_bus_unwatch_name(watch_id);
    }
    
    g_hash_table_destroy(watcher->items);
    g_hash_table_destroy(watcher->service_watchers);
    g_dbus_node_info_unref(watcher->introspection_data);
    g_free(watcher);
}

// Start the watcher (can be used as a standalone daemon or integrated)
int sni_watcher_start(SNIWatcher *watcher) {
    watcher->owner_id = g_bus_own_name(
        G_BUS_TYPE_SESSION,
        "org.kde.StatusNotifierWatcher",
        G_BUS_NAME_OWNER_FLAGS_NONE,
        on_bus_acquired,
        on_name_acquired,
        on_name_lost,
        watcher,
        NULL);
    
    return 0;
}

// Note: Main function removed - SNI watcher is now integrated into battery-bar
// Use sni_watcher_new() and sni_watcher_start() to initialize from battery-bar

