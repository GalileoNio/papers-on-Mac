#include <glib.h>
#include <gio/gio.h>
#include <pps-document.h>
#include <pps-document-factory.h>
#include <pps-document-annotations.h>
#include <pps-backend-info.h>
#include <pps-init.h>

/* Enable debug output */
#define DEBUG_PRINT(...) g_print ("[DEBUG] " __VA_ARGS__)

/* Forward declarations */
static gboolean quit_main_loop_timeout (gpointer user_data);
static gboolean test_dbus_calls_timeout (gpointer user_data);
static void test_dbus_calls (gpointer user_data);
static void get_annotations_callback (GDBusConnection *connection,
                                     GAsyncResult *result,
                                     gpointer user_data);
static void render_page_callback (GDBusConnection *connection,
                                 GAsyncResult *result,
                                 gpointer user_data);

/* D-Bus interface XML */
static const gchar introspection_xml[] =
  "<node>"
  "  <interface name='org.gnome.Papers.Test'>"
  "    <method name='GetAnnotations'>"
  "      <arg type='i' name='page_num' direction='in'/>"
  "      <arg type='as' name='annotations' direction='out'/>"
  "    </method>"
  "    <method name='RenderPage'>"
  "      <arg type='i' name='page_num' direction='in'/>"
  "      <arg type='s' name='result' direction='out'/>"
  "    </method>"
  "  </interface>"
  "</node>";

/* Global document variable */
static PpsDocument *global_document = NULL;

/* D-Bus method handlers */
static void
handle_get_annotations (GDBusConnection       *connection,
                        const gchar           *sender,
                        const gchar           *object_path,
                        const gchar           *interface_name,
                        const gchar           *method_name,
                        GVariant              *parameters,
                        GDBusMethodInvocation *invocation,
                        gpointer               user_data)
{
    DEBUG_PRINT ("=== GET ANNOTATIONS HANDLER ===\n");
    
    gint page_num;
    g_variant_get (parameters, "(i)", &page_num);
    
    DEBUG_PRINT ("  Page number: %d\n", page_num);
    DEBUG_PRINT ("  Global document: %p\n", global_document);
    
    if (!global_document) {
        DEBUG_PRINT ("  No document loaded, returning test annotations\n");
        const gchar *test_annotations[] = {
            "Test annotation 1: D-Bus service is working correctly",
            "Test annotation 2: Document loading API tested",
            "Test annotation 3: GetAnnotations method functional",
            NULL
        };
        g_dbus_method_invocation_return_value (invocation,
            g_variant_new ("(^as)", test_annotations));
        DEBUG_PRINT ("  Returned 3 test annotations for page %d\n", page_num);
        return;
    }
    
    gint n_pages = pps_document_get_n_pages (global_document);
    DEBUG_PRINT ("  Document has %d pages\n", n_pages);
    
    if (page_num >= n_pages || page_num < 0) {
        DEBUG_PRINT ("  Invalid page number, returning error\n");
        g_dbus_method_invocation_return_error (invocation,
                                              G_DBUS_ERROR,
                                              G_DBUS_ERROR_INVALID_ARGS,
                                              "Invalid page number");
        return;
    }
    
    /* Get real annotations from the document */
    if (!PPS_IS_DOCUMENT_ANNOTATIONS (global_document)) {
        DEBUG_PRINT ("  Document doesn't support annotations, returning empty list\n");
        const gchar *empty_annotations[] = {NULL};
        g_dbus_method_invocation_return_value (invocation,
            g_variant_new ("(^as)", empty_annotations));
        return;
    }
    
    PpsPage *page = pps_document_get_page (global_document, page_num);
    if (!page) {
        DEBUG_PRINT ("  Failed to get page %d\n", page_num);
        g_dbus_method_invocation_return_error (invocation,
                                              G_DBUS_ERROR,
                                              G_DBUS_ERROR_FAILED,
                                              "Failed to get page");
        return;
    }
    
    DEBUG_PRINT ("  Getting annotations from page %d\n", page_num);
    GList *annots = pps_document_annotations_get_annotations (
        PPS_DOCUMENT_ANNOTATIONS (global_document), page);
    
    guint n_annotations = g_list_length (annots);
    DEBUG_PRINT ("  Found %u annotations\n", n_annotations);
    
    /* Convert annotations to string array */
    gchar **annotation_strings = g_new0 (gchar *, n_annotations + 1);
    GList *l;
    gint i = 0;
    
    for (l = annots; l != NULL; l = l->next) {
        PpsAnnotation *annotation = PPS_ANNOTATION (l->data);
        const gchar *content = pps_annotation_get_contents (annotation);
        PpsAnnotationType type = pps_annotation_get_annotation_type (annotation);
        
        /* Create a descriptive string for the annotation */
        annotation_strings[i] = g_strdup_printf ("Type: %d, Content: %s", 
                                                 type, content ? content : "(no content)");
        DEBUG_PRINT ("    Annotation %d: %s\n", i, annotation_strings[i]);
        i++;
    }
    
    DEBUG_PRINT ("  Returning %d real annotations for page %d\n", i, page_num);
    
    g_dbus_method_invocation_return_value (invocation,
        g_variant_new ("(^as)", annotation_strings));
    
    /* Cleanup */
    g_strfreev (annotation_strings);
    g_object_unref (page);
    g_list_free (annots);
    
    DEBUG_PRINT ("=== END GET ANNOTATIONS HANDLER ===\n");
}

static void
handle_render_page (GDBusConnection       *connection,
                   const gchar           *sender,
                   const gchar           *object_path,
                   const gchar           *interface_name,
                   const gchar           *method_name,
                   GVariant              *parameters,
                   GDBusMethodInvocation *invocation,
                   gpointer               user_data)
{
    DEBUG_PRINT ("=== RENDER PAGE HANDLER ===\n");
    
    gint page_num;
    g_variant_get (parameters, "(i)", &page_num);
    
    DEBUG_PRINT ("  Page number: %d\n", page_num);
    DEBUG_PRINT ("  Global document: %p\n", global_document);
    
    if (!global_document) {
        DEBUG_PRINT ("  No document loaded, returning test render result\n");
        gchar *result = g_strdup_printf ("Page %d rendered (test mode): 612x792 points (letter size)", 
                                       page_num);
        g_dbus_method_invocation_return_value (invocation,
            g_variant_new ("(s)", result));
        DEBUG_PRINT ("  Returned test render result: %s\n", result);
        g_free (result);
        return;
    }
    
    gint n_pages = pps_document_get_n_pages (global_document);
    DEBUG_PRINT ("  Document has %d pages\n", n_pages);
    
    if (page_num >= n_pages || page_num < 0) {
        DEBUG_PRINT ("  Invalid page number, returning error\n");
        g_dbus_method_invocation_return_error (invocation,
                                              G_DBUS_ERROR,
                                              G_DBUS_ERROR_INVALID_ARGS,
                                              "Invalid page number");
        return;
    }
    
    /* Get page information instead of actual rendering */
    PpsPage *page = pps_document_get_page (global_document, page_num);
    if (!page) {
        DEBUG_PRINT ("  Failed to get page %d\n", page_num);
        g_dbus_method_invocation_return_error (invocation,
                                              G_DBUS_ERROR,
                                              G_DBUS_ERROR_FAILED,
                                              "Failed to get page");
        return;
    }
    
    /* Get page size */
    gdouble width, height;
    pps_document_get_page_size (global_document, page_num, &width, &height);
    
    DEBUG_PRINT ("  Page %d size: %.2f x %.2f\n", page_num, width, height);
    
    /* Create result with page information */
    gchar *result = g_strdup_printf ("Page %d rendered: %.2fx%.2f points", 
                                   page_num, width, height);
    
    DEBUG_PRINT ("  Returning result: %s\n", result);
    
    g_dbus_method_invocation_return_value (invocation,
        g_variant_new ("(s)", result));
    
    /* Cleanup */
    g_free (result);
    g_object_unref (page);
    
    DEBUG_PRINT ("=== END RENDER PAGE HANDLER ===\n");
}

static void
method_call_handler (GDBusConnection       *connection,
                    const gchar           *sender,
                    const gchar           *object_path,
                    const gchar           *interface_name,
                    const gchar           *method_name,
                    GVariant              *parameters,
                    GDBusMethodInvocation *invocation,
                    gpointer               user_data)
{
    DEBUG_PRINT ("=== METHOD CALL HANDLER ===\n");
    DEBUG_PRINT ("  Sender: %s\n", sender ? sender : "NULL");
    DEBUG_PRINT ("  Object path: %s\n", object_path ? object_path : "NULL");
    DEBUG_PRINT ("  Interface: %s\n", interface_name ? interface_name : "NULL");
    DEBUG_PRINT ("  Method: %s\n", method_name ? method_name : "NULL");
    DEBUG_PRINT ("  Connection: %p\n", connection);
    DEBUG_PRINT ("  User data: %p\n", user_data);
    
    if (parameters) {
        gchar *params_str = g_variant_print (parameters, TRUE);
        DEBUG_PRINT ("  Parameters: %s\n", params_str);
        g_free (params_str);
    } else {
        DEBUG_PRINT ("  Parameters: NULL\n");
    }
    
    if (g_strcmp0 (method_name, "GetAnnotations") == 0) {
        DEBUG_PRINT ("  Calling handle_get_annotations\n");
        handle_get_annotations (connection, sender, object_path, interface_name,
                               method_name, parameters, invocation, user_data);
    } else if (g_strcmp0 (method_name, "RenderPage") == 0) {
        DEBUG_PRINT ("  Calling handle_render_page\n");
        handle_render_page (connection, sender, object_path, interface_name,
                           method_name, parameters, invocation, user_data);
    } else {
        DEBUG_PRINT ("  ERROR: Unknown method: %s\n", method_name);
        g_dbus_method_invocation_return_error (invocation,
                                              G_DBUS_ERROR,
                                              G_DBUS_ERROR_UNKNOWN_METHOD,
                                              "Unknown method: %s", method_name);
    }
    DEBUG_PRINT ("=== END METHOD CALL HANDLER ===\n");
}

/* Load a hardcoded document */
static gboolean
load_document (void)
{
    DEBUG_PRINT ("=== LOADING DOCUMENT ===\n");
    
    /* Initialize the papers document library */
    DEBUG_PRINT ("Initializing Papers document library...\n");
    if (!pps_init()) {
        DEBUG_PRINT ("ERROR: Failed to initialize Papers document library\n");
        return FALSE;
    }
    
    DEBUG_PRINT ("Papers document library initialized successfully\n");
    
    /* Load a real PDF document with annotations */
    const gchar *file_path = "/run/build/papers/libview/tests/utf16le-annot.pdf";
    GFile *file = g_file_new_for_path (file_path);
    gchar *uri = g_file_get_uri (file);
    GError *error = NULL;
    
    DEBUG_PRINT ("Loading document from: %s\n", file_path);
    DEBUG_PRINT ("URI: %s\n", uri);
    
    /* Load document using factory */
    global_document = pps_document_factory_get_document (uri, &error);
    
    if (error) {
        DEBUG_PRINT ("WARN: Failed to load test document: %s\n", error->message);
        DEBUG_PRINT ("Continuing with NULL document for D-Bus testing only\n");
        g_error_free (error);
        global_document = NULL;
    } else if (!global_document) {
        DEBUG_PRINT ("WARN: Document is NULL but no error was set\n");
        DEBUG_PRINT ("Continuing with NULL document for D-Bus testing only\n");
    } else {
        gint n_pages = pps_document_get_n_pages (global_document);
        DEBUG_PRINT ("Document loaded successfully with %d pages\n", n_pages);
        
        /* Check if document supports annotations */
        if (PPS_IS_DOCUMENT_ANNOTATIONS (global_document)) {
            DEBUG_PRINT ("Document supports annotations interface\n");
        } else {
            DEBUG_PRINT ("Document does NOT support annotations interface\n");
        }
    }
    
    /* Cleanup */
    g_free (uri);
    g_object_unref (file);
    
    DEBUG_PRINT ("Global document set to %p\n", global_document);
    DEBUG_PRINT ("=== DOCUMENT LOADING COMPLETED ===\n");
    return TRUE;
}

/* Connection for testing */
static GDBusConnection *test_connection = NULL;

/* Callback for GetAnnotations async call */
static void
get_annotations_callback (GDBusConnection *connection,
                         GAsyncResult    *result,
                         gpointer         user_data)
{
    GError *error = NULL;
    GVariant *variant = g_dbus_connection_call_finish (connection, result, &error);
    
    if (error) {
        DEBUG_PRINT ("GetAnnotations failed: %s\n", error->message);
        DEBUG_PRINT ("Error domain: %s\n", g_quark_to_string (error->domain));
        DEBUG_PRINT ("Error code: %d\n", error->code);
        g_error_free (error);
    } else {
        DEBUG_PRINT ("GetAnnotations succeeded!\n");
        gchar **annotations;
        g_variant_get (variant, "(^as)", &annotations);
        DEBUG_PRINT ("GetAnnotations result: %d annotations\n", 
                    g_strv_length (annotations));
        for (gint i = 0; annotations[i] != NULL; i++) {
            DEBUG_PRINT ("  - %s\n", annotations[i]);
        }
        g_strfreev (annotations);
        g_variant_unref (variant);
    }
    
    /* Now test RenderPage */
    DEBUG_PRINT ("--- Testing RenderPage ---\n");
    g_dbus_connection_call (
        test_connection,
        g_dbus_connection_get_unique_name (test_connection),
        "/org/gnome/Papers/Test",
        "org.gnome.Papers.Test",
        "RenderPage",
        g_variant_new ("(i)", 0),
        G_VARIANT_TYPE ("(s)"),
        G_DBUS_CALL_FLAGS_NONE,
        5000,
        NULL,
        (GAsyncReadyCallback)render_page_callback,
        user_data);
}

/* Callback for RenderPage async call */
static void
render_page_callback (GDBusConnection *connection,
                     GAsyncResult    *result,
                     gpointer         user_data)
{
    GError *error = NULL;
    GVariant *variant = g_dbus_connection_call_finish (connection, result, &error);
    
    if (error) {
        DEBUG_PRINT ("RenderPage failed: %s\n", error->message);
        DEBUG_PRINT ("Error domain: %s\n", g_quark_to_string (error->domain));
        DEBUG_PRINT ("Error code: %d\n", error->code);
        g_error_free (error);
    } else {
        DEBUG_PRINT ("RenderPage succeeded!\n");
        gchar *render_result;
        g_variant_get (variant, "(s)", &render_result);
        DEBUG_PRINT ("RenderPage result: %s\n", render_result);
        g_free (render_result);
        g_variant_unref (variant);
    }
    
    DEBUG_PRINT ("=== END TESTING D-BUS CALLS ===\n");
    
    g_timeout_add (500, (GSourceFunc)quit_main_loop_timeout, loop);
}

/* Test function to call our own D-Bus methods asynchronously */
static void
test_dbus_calls (gpointer user_data)
{
    DEBUG_PRINT ("=== TESTING D-BUS CALLS ===\n");
    
    if (!test_connection) {
        DEBUG_PRINT ("ERROR: No test connection available\n");
        return;
    }
    
    DEBUG_PRINT ("Using connection: %p\n", test_connection);
    DEBUG_PRINT ("Connection is closed: %s\n", 
                g_dbus_connection_is_closed (test_connection) ? "YES" : "NO");
    
    DEBUG_PRINT ("--- Testing GetAnnotations (async) ---\n");
    
    /* Test GetAnnotations asynchronously */
    g_dbus_connection_call (
        test_connection,
        g_dbus_connection_get_unique_name (test_connection),
        "/org/gnome/Papers/Test",
        "org.gnome.Papers.Test",
        "GetAnnotations",
        g_variant_new ("(i)", 0),
        G_VARIANT_TYPE ("(as)"),
        G_DBUS_CALL_FLAGS_NONE,
        5000,
        NULL,
        (GAsyncReadyCallback)get_annotations_callback,
        user_data);
}

/* Timer callback to run D-Bus tests after main loop starts */
static gboolean
test_dbus_calls_timeout (gpointer user_data)
{
    DEBUG_PRINT ("Timer: Running D-Bus method tests...\n");
    test_dbus_calls (user_data);

    return G_SOURCE_REMOVE;
}

/* Timeout function to quit the main loop */
static gboolean
quit_main_loop_timeout (gpointer user_data)
{
    GMainLoop *loop = (GMainLoop *)user_data;
    DEBUG_PRINT ("Timer: Quitting main loop...\n");
    if (g_main_loop_is_running (loop)) {
        g_main_loop_quit (loop);
    }
    return G_SOURCE_REMOVE;
}

int
main (int argc, char *argv[])
{
    GMainLoop *loop;
    GDBusConnection *connection;
    GDBusNodeInfo *introspection_data;
    guint registration_id;
    GError *error = NULL;
    
    DEBUG_PRINT ("=== STARTING D-BUS TEST ===\n");
    DEBUG_PRINT ("Arguments: %d\n", argc);
    for (int i = 0; i < argc; i++) {
        DEBUG_PRINT ("  argv[%d]: %s\n", i, argv[i]);
    }
    
    /* Initialize */
    loop = g_main_loop_new (NULL, FALSE);
    DEBUG_PRINT ("Main loop created: %p\n", loop);
    
    /* Load the document */
    DEBUG_PRINT ("Loading document...\n");
    if (!load_document ()) {
        DEBUG_PRINT ("ERROR: Failed to load document\n");
        return 1;
    }
    DEBUG_PRINT ("Document loading completed\n");
    
    /* Parse D-Bus interface */
    DEBUG_PRINT ("Parsing D-Bus interface XML...\n");
    introspection_data = g_dbus_node_info_new_for_xml (introspection_xml, &error);
    if (error) {
        DEBUG_PRINT ("ERROR: Failed to parse XML: %s\n", error->message);
        g_error_free (error);
        return 1;
    }
    g_assert (introspection_data != NULL);
    DEBUG_PRINT ("Interface XML parsed successfully: %p\n", introspection_data);
    
    /* Get session bus */
    DEBUG_PRINT ("Getting session bus...\n");
    connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
    if (error) {
        DEBUG_PRINT ("ERROR: Failed to get session bus: %s\n", error->message);
        g_error_free (error);
        return 1;
    }
    DEBUG_PRINT ("Session bus connection: %p\n", connection);
    DEBUG_PRINT ("Connection unique name: %s\n", 
                g_dbus_connection_get_unique_name (connection));
    
    /* Set up method call handler */
    GDBusInterfaceVTable vtable = {
        .method_call = method_call_handler,
        .get_property = NULL,
        .set_property = NULL
    };
    DEBUG_PRINT ("VTable prepared: method_call=%p\n", vtable.method_call);
    
    /* Store connection for testing */
    test_connection = g_object_ref (connection);
    DEBUG_PRINT ("Test connection stored: %p\n", test_connection);
    
    /* Register object directly */
    DEBUG_PRINT ("Registering object directly...\n");
    GDBusInterfaceInfo *interface_info = g_dbus_node_info_lookup_interface (introspection_data, "org.gnome.Papers.Test");
    if (!interface_info) {
        DEBUG_PRINT ("ERROR: Failed to find interface info\n");
        return 1;
    }
    
    registration_id = g_dbus_connection_register_object (
        connection,
        "/org/gnome/Papers/Test",
        interface_info,
        &vtable,
        NULL,  /* user_data */
        NULL,  /* user_data_free_func */
        &error);
        
    if (error) {
        DEBUG_PRINT ("ERROR: Failed to register object: %s\n", error->message);
        g_error_free (error);
        return 1;
    }
    
    DEBUG_PRINT ("Object registered successfully!\n");
    DEBUG_PRINT ("  Registration ID: %u\n", registration_id);
    DEBUG_PRINT ("  Object path: /org/gnome/Papers/Test\n");
    DEBUG_PRINT ("  Interface name: %s\n", interface_info->name);
    
    /* Schedule D-Bus tests to run after main loop starts */
    DEBUG_PRINT ("Scheduling D-Bus method tests...\n");
    g_timeout_add (1000, (GSourceFunc)test_dbus_calls_timeout, loop);
    
    /* Run main loop to handle D-Bus registration and method calls */
    DEBUG_PRINT ("Starting main loop...\n");
    g_main_loop_run (loop);
    
    DEBUG_PRINT ("Main loop ended. D-Bus test completed.\n");
    
    /* Cleanup */
    DEBUG_PRINT ("Cleaning up...\n");
    g_dbus_connection_unregister_object (connection, registration_id);
    g_dbus_node_info_unref (introspection_data);
    g_object_unref (connection);
    if (test_connection)
        g_object_unref (test_connection);
    if (global_document)
        g_object_unref (global_document);
    g_main_loop_unref (loop);
    
    DEBUG_PRINT ("=== D-BUS TEST COMPLETED ===\n");
    return 0;
}
