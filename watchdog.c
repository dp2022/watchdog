/**
 * Watchdog Daemon
 * A Linux daemon/application that periodically scans for BLE devices
 * and triggers functions based on device presence
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <syslog.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#include <time.h>
#include <stdbool.h>
#include <getopt.h>
#include <glib.h>
#include <gio/gio.h>

/* Uncomment to skip execution of the code when devices are not detected. Usefull for tests.*/
#define SKIP_EXECUTION

/* Configuration constants */
#define SCAN_DURATION_SEC 40
#define SLEEP_DURATION_SEC 80
#define PID_FILE "/run/watchdog.pid"
#define LOG_FILE "/var/log/watchdog.log"
#define MAX_MAC_COUNT 3
#define MAC_STRING_LEN 18
#define RSSI_THRESHOLD -90  /* Device must have RSSI stronger than -70 dBm to be considered "found" */
/*
    RSSI:
        * 0 do -30 dBm: Extremly close (several centimetres)
        * -30 do -50 dBm: Very close (1-3 meters)
        * -50 do -70 dBm: Medium range (3-10 meters)
        * -70 do -90 dBm: Far (10-20 meters)
        * Below -90 dBm: Very far or poor connection
*/

/* BlueZ D-Bus constants */
#define BLUEZ_BUS_NAME "org.bluez"
#define BLUEZ_ADAPTER_INTERFACE "org.bluez.Adapter1"
#define BLUEZ_DEVICE_INTERFACE "org.bluez.Device1"
#define BLUEZ_OBJECT_MANAGER_INTERFACE "org.freedesktop.DBus.ObjectManager"

/* Global variables */
static volatile sig_atomic_t keep_running = 1;
static bool daemon_mode = false;
static FILE *log_file = NULL;
static int consecutive_not_found_count = 0;

// Structure to hold adapter information
typedef struct {
    char *object_path;
    int powered;
} BluetoothAdapter;

/* MAC address list structure */
typedef struct {
    char mac_addresses[MAX_MAC_COUNT][MAC_STRING_LEN];
    int count;
} mac_list_t;

static mac_list_t target_macs = {
    .mac_addresses = {
        "01:02:03:04:05:06", /* Beacon #1 */
        "02:03:04:05:06:07"  /* Beacon #2 */
    },
    .count = 2
};

/* Function prototypes */
static void signal_handler(int sig);
static void daemonize(void);
static bool check_root_privileges(void);
static void log_message(const char *format, ...);
static void first_not_found_function(void);
static void second_not_found_function(void);
static bool scan_for_ble_devices(GDBusConnection *connection);
static bool is_target_device_by_mac(const char *mac_address);
static GDBusConnection* get_dbus_connection(void);
static char* get_adapter_path(GDBusConnection *connection);
static bool start_discovery(GDBusConnection *connection, const char *adapter_path);
static bool stop_discovery(GDBusConnection *connection, const char *adapter_path);
static GVariant* get_managed_objects(GDBusConnection *connection);
static void cleanup_resources(GDBusConnection *connection);
static void main_loop(void);
static void print_usage(const char *program_name);
static bool is_bluetooth_enabled(GDBusConnection *connection);
static void bluetooth_enable(const gboolean enable, GDBusConnection *connection);

/* Signal handler for graceful shutdown */
static void signal_handler(int sig) {
    if (sig == SIGTERM || sig == SIGINT) {
        keep_running = 0;
        log_message("Received signal %d, shutting down gracefully", sig);
    }
}

/* Write formatted message to log */
static void log_message(const char *format, ...) {
    va_list args;
    time_t now;
    char time_buffer[32];
    
    time(&now);
    strftime(time_buffer, sizeof(time_buffer), "%Y-%m-%d %H:%M:%S", localtime(&now));
    
    va_start(args, format);
    
    if (daemon_mode) {
        vsyslog(LOG_INFO, format, args);
    } else {
        fprintf(stdout, "[%s] ", time_buffer);
        vfprintf(stdout, format, args);
        fprintf(stdout, "\n");
        fflush(stdout);
    }

    va_end(args);
    
    if (log_file) {
        va_start(args, format);

        fprintf(log_file, "[%s] ", time_buffer);
        vfprintf(log_file, format, args);
        fprintf(log_file, "\n");
        fflush(log_file);

        va_end(args);
    }
    
}

/* Check if running as root */
static bool check_root_privileges(void) {
    if (getuid() != 0) {
        return false;
    }
    return true;
}

/* Convert process to daemon */
static void daemonize(void) {
    pid_t pid, sid;
    int fd;
    FILE *pid_file;
    
    /* Fork off the parent process */
    pid = fork();
    if (pid < 0) {
        exit(EXIT_FAILURE);
    }
    if (pid > 0) {
        /* Parent process - exit without writing PID file here */
        exit(EXIT_SUCCESS);
    }
    
    /* Child process continues here */
    
    /* Change file mode mask */
    umask(0);
    
    /* Open syslog */
    openlog("watchdog", LOG_PID | LOG_NDELAY, LOG_DAEMON);
    
    /* Create a new SID for the child process */
    sid = setsid();
    if (sid < 0) {
        syslog(LOG_ERR, "Failed to create new session");
        exit(EXIT_FAILURE);
    }
    
    /* Change the current working directory */
    if (chdir("/") < 0) {
        syslog(LOG_ERR, "Failed to change directory to /");
        exit(EXIT_FAILURE);
    }
    
    /* Redirect standard file descriptors to /dev/null */
    fd = open("/dev/null", O_RDWR);
    if (fd != -1) {
        dup2(fd, STDIN_FILENO);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd > 2) {
            close(fd);
        }
    }
    
    /* Now write the PID file as the daemon process */
    pid_file = fopen(PID_FILE, "w");
    if (pid_file) {
        fprintf(pid_file, "%d\n", getpid());
        fclose(pid_file);
        syslog(LOG_INFO, "PID file created: %s", PID_FILE);
    } else {
        syslog(LOG_WARNING, "Could not create PID file %s: %s", PID_FILE, strerror(errno));
        /* Continue anyway - PID file is not critical for operation */
    }
    
    daemon_mode = true;
    log_message("Daemon started successfully with PID %d", getpid());
}

/* First function called when devices not found */
static void first_not_found_function(void) {
    log_message("ALERT: No target devices found - executing first step");

    #ifndef SKIP_EXECUTION

    /* Your 1'st step code */

    #endif /* SKIP_EXECUTION */
}

/* Second function called when devices not found twice */
static void second_not_found_function(void) {
    log_message("CRITICAL: No target devices found twice - executing second step");

    #ifndef SKIP_EXECUTION

    /* Your 2'nd step code */

    #endif /* SKIP_EXECUTION */
}

/* Get D-Bus connection */
static GDBusConnection* get_dbus_connection(void) {
    GError *error = NULL;
    GDBusConnection *connection = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
    
    if (error) {
        log_message("Failed to get D-Bus connection: %s", error->message);
        g_error_free(error);
        return NULL;
    }
    
    return connection;
}

/* Get the first available Bluetooth adapter path */
static char* get_adapter_path(GDBusConnection *connection) {
    GError *error = NULL;
    GVariant *result;
    GVariantIter *objects;
    const gchar *object_path;
    GVariant *interfaces_and_properties;
    char *adapter_path = NULL;
    
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        "/",
        BLUEZ_OBJECT_MANAGER_INTERFACE,
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to get managed objects: %s", error->message);
        g_error_free(error);
        return NULL;
    }
    
    g_variant_get(result, "(a{oa{sa{sv}}})", &objects);
    
    while (g_variant_iter_next(objects, "{&o@a{sa{sv}}}", &object_path, &interfaces_and_properties)) {
        if (g_variant_lookup_value(interfaces_and_properties, BLUEZ_ADAPTER_INTERFACE, NULL)) {
            adapter_path = g_strdup(object_path);
            g_variant_unref(interfaces_and_properties);
            break;
        }
        g_variant_unref(interfaces_and_properties);
    }
    
    g_variant_iter_free(objects);
    g_variant_unref(result);
    
    return adapter_path;
}

/* Start BLE discovery */
static bool start_discovery(GDBusConnection *connection, const char *adapter_path) {
    GError *error = NULL;
    GVariant *result;
    
    // log_message("Starting BLE discovery on adapter: %s", adapter_path);
    
    /* Set discovery filter for BLE only */
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&builder, "{sv}", "Transport", g_variant_new_string("le"));
    
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        adapter_path,
        BLUEZ_ADAPTER_INTERFACE,
        "SetDiscoveryFilter",
        g_variant_new("(a{sv})", &builder),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to set discovery filter: %s", error->message);
        g_error_free(error);
        return false;
    }
    
    if (result) {
        g_variant_unref(result);
    }
    
    /* Start discovery */
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        adapter_path,
        BLUEZ_ADAPTER_INTERFACE,
        "StartDiscovery",
        NULL,
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to start discovery: %s", error->message);
        g_error_free(error);
        return false;
    }
    
    if (result) {
        g_variant_unref(result);
    }
    
    return true;
}

/* Stop BLE discovery */
static bool stop_discovery(GDBusConnection *connection, const char *adapter_path) {
    GError *error = NULL;
    GVariant *result;
    
    // log_message("Stopping BLE discovery");
    
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        adapter_path,
        BLUEZ_ADAPTER_INTERFACE,
        "StopDiscovery",
        NULL,
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        /* StopDiscovery might fail if discovery wasn't running, which is ok */
        g_error_free(error);
    }
    
    if (result) {
        g_variant_unref(result);
    }
    
    return true;
}

/* Get all managed objects (devices) */
static GVariant* get_managed_objects(GDBusConnection *connection) {
    GError *error = NULL;
    GVariant *result;
    
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        "/",
        BLUEZ_OBJECT_MANAGER_INTERFACE,
        "GetManagedObjects",
        NULL,
        G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to get managed objects: %s", error->message);
        g_error_free(error);
        return NULL;
    }
    
    return result;
}

/* Check if device MAC address is in target list */
static bool is_target_device_by_mac(const char *mac_address) {
    if (!mac_address) {
        return false;
    }
    
    for (int i = 0; i < target_macs.count; i++) {
        /* Case-insensitive MAC address comparison */
        if (g_ascii_strcasecmp(mac_address, target_macs.mac_addresses[i]) == 0) {
            return true;
        }
    }
    
    return false;
}

/* Scan for BLE devices */
static bool scan_for_ble_devices(GDBusConnection *connection) {
    char *adapter_path;
    GVariant *objects;
    GVariantIter *object_iter;
    const gchar *object_path;
    GVariant *interfaces_and_properties;
    GVariant *device_properties;
    bool device_found = false;
    int devices_scanned = 0;
    
    /* Get adapter path */
    adapter_path = get_adapter_path(connection);
    if (!adapter_path) {
        log_message("No Bluetooth adapter found");
        return false;
    }
    
    /* Start discovery */
    if (!start_discovery(connection, adapter_path)) {
        g_free(adapter_path);
        return false;
    }
    
    /* Scan for specified duration */
    log_message("Scanning for BLE devices for %d seconds...", SCAN_DURATION_SEC);
    sleep(SCAN_DURATION_SEC);
    
    /* Get all discovered devices */
    objects = get_managed_objects(connection);
    if (!objects) {
        stop_discovery(connection, adapter_path);
        g_free(adapter_path);
        return false;
    }
    
    /* Parse discovered devices */
    g_variant_get(objects, "(a{oa{sa{sv}}})", &object_iter);
    
    while (g_variant_iter_next(object_iter, "{&o@a{sa{sv}}}", &object_path, &interfaces_and_properties)) {
        device_properties = g_variant_lookup_value(interfaces_and_properties, BLUEZ_DEVICE_INTERFACE, G_VARIANT_TYPE("a{sv}"));
        
        if (device_properties) {
            devices_scanned++;
            
            /* Get device MAC address */
            GVariant *addr_variant = g_variant_lookup_value(device_properties, "Address", G_VARIANT_TYPE_STRING);
            if (addr_variant) {
                const gchar *address = g_variant_get_string(addr_variant, NULL);
                
                /* Check if this device MAC is in our target list */
                if (is_target_device_by_mac(address)) {
                    /* Get device RSSI to check distance */
                    GVariant *rssi_variant = g_variant_lookup_value(device_properties, "RSSI", G_VARIANT_TYPE_INT16);
                    
                    if (rssi_variant) {
                        gint16 rssi = g_variant_get_int16(rssi_variant);
                        
                        /* Get device name for better logging */
                        GVariant *name_variant = g_variant_lookup_value(device_properties, "Name", G_VARIANT_TYPE_STRING);
                        const gchar *name = name_variant ? g_variant_get_string(name_variant, NULL) : "Unknown";
                        
                        /* Check if device is close enough based on RSSI */
                        if (rssi >= RSSI_THRESHOLD) {
                            log_message("Found target device: %s (Name: %s, RSSI: %d dBm) - ACCEPTED", 
                                       address, name, rssi);
                            device_found = true;
                        } else {
                            log_message("Found target device: %s (Name: %s, RSSI: %d dBm) - TOO FAR (threshold: %d dBm)", 
                                       address, name, rssi, RSSI_THRESHOLD);
                            /* Device is too far, treat as not found */
                        }
                        
                        if (name_variant) {
                            g_variant_unref(name_variant);
                        }
                        g_variant_unref(rssi_variant);
                    } else {
                        /* If RSSI is not available (rare case), log it */
                        log_message("Target device %s found but RSSI not available - treating as not found", address);
                    }
                }
                
                g_variant_unref(addr_variant);
            }
            
            g_variant_unref(device_properties);
        }
        
        g_variant_unref(interfaces_and_properties);
    }
    
    g_variant_iter_free(object_iter);
    g_variant_unref(objects);
    
    /* Stop discovery */
    stop_discovery(connection, adapter_path);
    g_free(adapter_path);
    
    log_message("Scan complete. Devices scanned: %d, Target devices found and in range: %s", 
                devices_scanned, device_found ? "Yes" : "No");
    
    return device_found;
}

/* Clean up resources */
static void cleanup_resources(GDBusConnection *connection) {
    if (connection) {
        g_object_unref(connection);
    }
}

/* Check if Bluetooth adapter is enabled */
static bool is_bluetooth_enabled(GDBusConnection *connection) {
    GError *error = NULL;
    GVariant *result;
    GVariant *powered_variant;
    gboolean powered = FALSE;
    char *adapter_path;
    
    /* Get adapter path */
    adapter_path = get_adapter_path(connection);
    if (!adapter_path) {
        log_message("No Bluetooth adapter found");
        return false;
    }
    
    /* Get adapter properties */
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        adapter_path,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", BLUEZ_ADAPTER_INTERFACE, "Powered"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to get adapter power state: %s", error->message);
        g_error_free(error);
        g_free(adapter_path);
        return false;
    }
    
    /* Extract the powered state */
    g_variant_get(result, "(v)", &powered_variant);
    powered = g_variant_get_boolean(powered_variant);
    
    g_variant_unref(powered_variant);
    g_variant_unref(result);
    g_free(adapter_path);
    
    if (!powered) {
        log_message("Bluetooth adapter is disabled");
    }
    
    return powered;
}

static void bluetooth_enable(const gboolean enable, GDBusConnection *connection) {
    GError *error = NULL;
    GVariant *result;
    char *adapter_path;
    
    /* First check if already enabled */
    if (enable == is_bluetooth_enabled(connection)) {
        log_message("Bluetooth adapter is already %s", enable ? "enabled" : "disabled");
        return;
    }
    
    /* Get adapter path */
    adapter_path = get_adapter_path(connection);
    if (!adapter_path) {
        log_message("No Bluetooth adapter found - cannot enable");
        return;
    }

    log_message("%s Bluetooth adapter...", enable ? "Enabling" : "Disabling");
    
    /* Set Powered property to true */
    result = g_dbus_connection_call_sync(
        connection,
        BLUEZ_BUS_NAME,
        adapter_path,
        "org.freedesktop.DBus.Properties",
        "Set",
        g_variant_new("(ssv)", 
            BLUEZ_ADAPTER_INTERFACE, 
            "Powered", 
            g_variant_new_boolean(enable)
        ),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error
    );
    
    if (error) {
        log_message("Failed to %s Bluetooth adapter: %s", enable ? "enable" : "disable", error->message);
        g_error_free(error);
        g_free(adapter_path);
        return;
    }
    
    if (result) {
        g_variant_unref(result);
    }
    
    g_free(adapter_path);
    
    /* Wait a moment for the adapter to power up */
    sleep(1);
    
    /* Verify it's now enabled */
    if (enable == is_bluetooth_enabled(connection)) {
        log_message("Bluetooth adapter successfully %s", enable ? "enabled" : "disabled");
    } else {
        log_message("Error during %s Bluetooth adapter", enable ? "enabling" : "disabling");
    }
}

/* Main scanning loop */
static void main_loop(void) {
    GDBusConnection *connection;
    bool device_found;
    
    log_message("Starting Watchdog main loop");
    
    /* Initialize GLib type system (only for older GLib versions) */
#if !GLIB_CHECK_VERSION(2, 36, 0)
    g_type_init();
#endif
    
    /* Get D-Bus connection */
    connection = get_dbus_connection();
    if (!connection) {
        log_message("Failed to establish D-Bus connection");
        return;
    }
    
    while (keep_running) {

        /* Turn on bluetooth when necessary */
        if (!is_bluetooth_enabled(connection)) {
            bluetooth_enable(TRUE, connection);
            if (!is_bluetooth_enabled(connection)) {
                for (int i = 0; i < 10; i++) {
                    sleep(1);
                }
                continue;
            }
        }

        /* Perform BLE scan */
        device_found = scan_for_ble_devices(connection);
        
        if (device_found) {
            /* Reset counter when device is found */
            consecutive_not_found_count = 0;
            // log_message("Target device detected, resetting counter");
        } else {
            /* Increment counter and call appropriate function */
            consecutive_not_found_count++;
            // log_message("Target device not found. Consecutive count: %d", consecutive_not_found_count);
            
            if (consecutive_not_found_count == 1) {
                first_not_found_function();
            } else if (consecutive_not_found_count == 2) {
                second_not_found_function();
            }
            /* For counts >= 3, no functions are called as per requirements */
        }
        
        if (keep_running) {
            // log_message("Sleeping for %d seconds before next scan", SLEEP_DURATION_SEC);
            
            /* Sleep with interruption check */
            int sleep_time = SLEEP_DURATION_SEC;
            if (consecutive_not_found_count > 0) {
                sleep_time = sleep_time / 2;
            }
            for (int i = 0; i < sleep_time && keep_running; i++) {
                sleep(1);
            }
        }
    }
    
    /* Clean up */
    cleanup_resources(connection);
    log_message("Main loop terminated");
}

/* Print usage information */
static void print_usage(const char *program_name) {
    printf("Usage: %s [OPTIONS]\n", program_name);
    printf("Watchdog - Monitors BLE devices and triggers actions based on presence\n\n");
    printf("Options:\n");
    printf("  -d, --daemon     Run as daemon\n");
    printf("  -h, --help       Show this help message\n");
    printf("  -v, --version    Show version information\n");
    printf("\nWhen run without -d flag, requires root privileges.\n");
}

/* Main entry point */
int main(int argc, char *argv[]) {
    int opt;
    bool run_as_daemon = false;
    
    /* Parse command line options */
    static struct option long_options[] = {
        {"daemon", no_argument, 0, 'd'},
        {"help", no_argument, 0, 'h'},
        {"version", no_argument, 0, 'v'},
        {0, 0, 0, 0}
    };
    
    while ((opt = getopt_long(argc, argv, "dhv", long_options, NULL)) != -1) {
        switch (opt) {
            case 'd':
                run_as_daemon = true;
                break;
            case 'h':
                print_usage(argv[0]);
                return EXIT_SUCCESS;
            case 'v':
                printf("Watchdog Daemon v1.0.0\n");
                return EXIT_SUCCESS;
            default:
                print_usage(argv[0]);
                return EXIT_FAILURE;
        }
    }
    
    /* Check root privileges if not running as daemon */
    if (!run_as_daemon && !check_root_privileges()) {
        fprintf(stderr, "Error: This program must be run as root when not in daemon mode.\n");
        fprintf(stderr, "Try: sudo %s\n", argv[0]);
        return EXIT_FAILURE;
    }
    
    /* Ensure /var/run directory exists and is writable */
    if (access("/var/run", W_OK) != 0) {
        fprintf(stderr, "Warning: /var/run is not writable. PID file creation may fail.\n");
        fprintf(stderr, "Consider running with sudo or checking permissions.\n");
    }
    
    /* Open log file */
    log_file = fopen(LOG_FILE, "a");
    if (!log_file) {
        fprintf(stderr, "Warning: Could not open log file %s: %s\n", LOG_FILE, strerror(errno));
    }
    
    /* Setup signal handlers */
    signal(SIGTERM, signal_handler);
    signal(SIGINT, signal_handler);
    signal(SIGHUP, SIG_IGN);  /* Ignore hangup signal */
    
    /* Fork to daemon if requested */
    if (run_as_daemon) {
        daemonize();
    } else {
        log_message("Starting Watchdog in foreground mode");
    }
    
    /* Run the main loop */
    main_loop();
    
    /* Cleanup */
    if (daemon_mode) {
        closelog();
        /* Remove PID file */
        if (unlink(PID_FILE) == -1) {
            syslog(LOG_WARNING, "Could not remove PID file: %s", strerror(errno));
        }
    }
    
    if (log_file) {
        log_message("Watchdog shutting down");
        fclose(log_file);
    }
    
    return EXIT_SUCCESS;
}
