use crate::deps::*;
use crate::signature_manager::PpsSignatureManager;
use std::cell::OnceCell;

// Preview dimensions for signature list items
const SIGNATURE_PREVIEW_MAX_WIDTH: f64 = 120.0;
const SIGNATURE_PREVIEW_MAX_HEIGHT: f64 = 60.0;

mod imp {
    use super::*;

    #[derive(Debug, CompositeTemplate)]
    #[template(resource = "/org/gnome/papers/ui/visual-signature-chooser.ui")]
    pub struct PpsVisualSignatureChooser {
        #[template_child]
        pub(super) signatures_stack: TemplateChild<gtk::Stack>,
        #[template_child]
        pub(super) empty_state: TemplateChild<adw::StatusPage>,
        #[template_child]
        pub(super) list_container: TemplateChild<gtk::Box>,
        #[template_child]
        pub(super) signatures_listbox: TemplateChild<gtk::ListBox>,

        // Backend manager
        pub(super) signature_manager: OnceCell<PpsSignatureManager>,

        // Track selected signature ID
        pub(super) selected_signature_id: RefCell<Option<String>>,

        // Hidden dummy radio button for proper grouping (ensures single signature shows as radio)
        pub(super) dummy_radio_button: gtk::CheckButton,
    }

    impl Default for PpsVisualSignatureChooser {
        fn default() -> Self {
            Self {
                signatures_stack: Default::default(),
                empty_state: Default::default(),
                list_container: Default::default(),
                signatures_listbox: Default::default(),
                signature_manager: Default::default(),
                selected_signature_id: Default::default(),
                dummy_radio_button: gtk::CheckButton::builder().visible(false).build(),
            }
        }
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsVisualSignatureChooser {
        const NAME: &'static str = "PpsVisualSignatureChooser";
        type Type = super::PpsVisualSignatureChooser;
        type ParentType = gtk::Box;

        fn class_init(klass: &mut Self::Class) {
            klass.bind_template();
            klass.set_css_name("pps-visual-signature-chooser");
        }

        fn instance_init(obj: &InitializingObject<Self>) {
            obj.init_template();
        }
    }

    impl ObjectImpl for PpsVisualSignatureChooser {
        fn signals() -> &'static [glib::subclass::Signal] {
            use std::sync::OnceLock;
            static SIGNALS: OnceLock<Vec<glib::subclass::Signal>> = OnceLock::new();
            SIGNALS.get_or_init(|| {
                vec![
                    glib::subclass::Signal::builder("selection-changed")
                        .param_types([Option::<String>::static_type()])
                        .build(),
                    glib::subclass::Signal::builder("has-signatures-changed")
                        .param_types([bool::static_type()])
                        .build(),
                ]
            })
        }

        fn constructed(&self) {
            self.parent_constructed();
        }
    }

    impl WidgetImpl for PpsVisualSignatureChooser {}
    impl BoxImpl for PpsVisualSignatureChooser {}
}

glib::wrapper! {
    pub struct PpsVisualSignatureChooser(ObjectSubclass<imp::PpsVisualSignatureChooser>)
        @extends gtk::Box, gtk::Widget,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget, gtk::Orientable;
}

impl Default for PpsVisualSignatureChooser {
    fn default() -> Self {
        Self::new()
    }
}

impl PpsVisualSignatureChooser {
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    // Initialize the widget with a signature manager
    pub fn set_signature_manager(
        &self,
        signature_manager: &crate::signature_manager::PpsSignatureManager,
    ) {
        if self
            .imp()
            .signature_manager
            .set(signature_manager.clone())
            .is_err()
        {
            log::warn!("Signature manager was already set");
            return;
        }

        // Connect to signatures-list-changed signal
        signature_manager.connect_closure(
            "signatures-list-changed",
            false,
            glib::closure_local!(
                #[weak(rename_to = chooser)]
                self,
                move |_: &crate::signature_manager::PpsSignatureManager| {
                    chooser.refresh_signature_list();
                }
            ),
        );

        // Load initial signatures
        self.refresh_signature_list();
    }

    // Refresh the signature list from backend
    pub fn refresh_signature_list(&self) {
        let imp = self.imp();
        let manager = imp.signature_manager.get().unwrap();

        // Clear selection
        imp.selected_signature_id.replace(None);

        // Clear existing signature rows (keep add button)
        // Remove only rows that have signature-id data
        let mut index = 0;
        while let Some(row) = imp.signatures_listbox.row_at_index(index) {
            let has_signature_id: bool = unsafe { row.data::<String>("signature-id").is_some() };

            if has_signature_id {
                imp.signatures_listbox.remove(&row);
                // Don't increment index since we just removed a row
            } else {
                index += 1;
            }
        }

        // Get signatures from backend
        let signatures = manager.list_signatures();

        if signatures.is_empty() {
            // Show empty state status page
            imp.signatures_stack.set_visible_child(&*imp.empty_state);
            self.emit_by_name::<()>("selection-changed", &[&Option::<String>::None]);
            self.emit_by_name::<()>("has-signatures-changed", &[&false]);
        } else {
            // Show list container
            imp.signatures_stack.set_visible_child(&*imp.list_container);
            self.emit_by_name::<()>("has-signatures-changed", &[&true]);

            // Add signature rows before the "Add Signature" button
            // Insert at index 0 (before add button)
            for (index, sig) in signatures.iter().enumerate() {
                let row = self.create_signature_row(sig);
                imp.signatures_listbox.insert(&row, index as i32);
            }
        }
    }

    // Create a row widget for a signature
    fn create_signature_row(
        &self,
        sig: &crate::signature_manager::SignatureMetadata,
    ) -> adw::ActionRow {
        // Create ActionRow for proper hover/activatable behavior
        let row = adw::ActionRow::builder().build();

        // 1. Add radio button as prefix (leftmost)
        // Use hidden dummy radio button as group to ensure proper radio appearance even with single item
        let imp = self.imp();
        let radio_button = gtk::CheckButton::builder()
            .group(&imp.dummy_radio_button)
            .valign(gtk::Align::Center)
            .build();

        // Connect radio button toggled signal
        let signature_id = sig.id.clone();
        radio_button.connect_toggled(glib::clone!(
            #[weak(rename_to = chooser)]
            self,
            move |button| {
                if button.is_active() {
                    chooser.on_radio_button_selected(&signature_id);
                }
            }
        ));

        // 2. Add signature image preview as prefix first (add_prefix prepends)
        let manager = self.imp().signature_manager.get().unwrap();
        if let Some(image_path) = manager.get_signature_path(&sig.id) {
            if let Ok(pixbuf) = gdk::gdk_pixbuf::Pixbuf::from_file(&image_path) {
                let scale = (SIGNATURE_PREVIEW_MAX_WIDTH / pixbuf.width() as f64)
                    .min(SIGNATURE_PREVIEW_MAX_HEIGHT / pixbuf.height() as f64)
                    .min(1.0);

                let new_width = (pixbuf.width() as f64 * scale) as i32;
                let new_height = (pixbuf.height() as f64 * scale) as i32;

                if let Some(scaled_pixbuf) = pixbuf.scale_simple(
                    new_width,
                    new_height,
                    gdk::gdk_pixbuf::InterpType::Bilinear,
                ) {
                    let texture = gdk::Texture::for_pixbuf(&scaled_pixbuf);
                    let picture = gtk::Picture::builder()
                        .paintable(&texture)
                        .can_shrink(false)
                        .content_fit(gtk::ContentFit::Contain)
                        .width_request(new_width)
                        .height_request(new_height)
                        .build();

                    row.add_prefix(&picture);
                }
            }
        }

        // Add radio button as prefix last (will appear leftmost since add_prefix prepends)
        row.add_prefix(&radio_button);
        row.set_activatable_widget(Some(&radio_button));

        // 3. Add edit button as suffix
        let edit_button = gtk::Button::builder()
            .icon_name("document-edit-symbolic")
            .valign(gtk::Align::Center)
            .css_classes(vec!["flat", "circular"])
            .tooltip_text("Edit signature")
            .build();

        let signature_id = sig.id.clone();
        edit_button.connect_clicked(glib::clone!(
            #[weak(rename_to = chooser)]
            self,
            move |_| {
                chooser.edit_signature(&signature_id);
            }
        ));

        row.add_suffix(&edit_button);

        // 4. Add delete button as suffix
        let remove_button = gtk::Button::builder()
            .icon_name("user-trash-symbolic")
            .valign(gtk::Align::Center)
            .css_classes(vec!["flat", "circular"])
            .tooltip_text("Remove signature")
            .build();

        let signature_id = sig.id.clone();
        remove_button.connect_clicked(glib::clone!(
            #[weak(rename_to = chooser)]
            self,
            move |_| {
                chooser.remove_signature_with_undo(&signature_id);
            }
        ));

        row.add_suffix(&remove_button);

        // Store signature ID and radio button reference using GObject data
        unsafe {
            row.set_data("signature-id", sig.id.clone());
            row.set_data("radio-button", radio_button);
        }

        row
    }

    // Handle radio button selection
    fn on_radio_button_selected(&self, signature_id: &str) {
        let imp = self.imp();

        imp.selected_signature_id
            .replace(Some(signature_id.to_string()));

        self.emit_by_name::<()>("selection-changed", &[&Some(signature_id.to_string())]);
    }

    /// Get the signature manager
    pub fn signature_manager(&self) -> &PpsSignatureManager {
        self.imp().signature_manager.get().unwrap()
    }

    pub fn get_selected_signature(&self) -> Option<String> {
        self.imp().selected_signature_id.borrow().clone()
    }

    pub fn set_selected_signature(&self, signature_id: &str) {
        let imp = self.imp();
        let listbox = &imp.signatures_listbox;

        // Iterate through all rows to find the one with matching signature ID
        let mut index = 0;
        while let Some(row) = listbox.row_at_index(index) {
            // Check if this row has the matching signature ID
            let row_sig_id: Option<String> = unsafe {
                row.data::<String>("signature-id")
                    .as_ref()
                    .map(|ptr| ptr.as_ref().clone())
            };

            if row_sig_id.as_deref() == Some(signature_id) {
                let radio: Option<gtk::CheckButton> = unsafe {
                    row.data::<gtk::CheckButton>("radio-button")
                        .as_ref()
                        .map(|ptr| ptr.as_ref().clone())
                };

                if let Some(radio) = radio {
                    radio.set_active(true);
                    log::info!("Auto-selected signature: {}", signature_id);
                    return;
                }
            }
            index += 1;
        }

        // Signature not found, select the first one as fallback
        if let Some(row) = listbox.row_at_index(0) {
            let radio: Option<gtk::CheckButton> = unsafe {
                row.data::<gtk::CheckButton>("radio-button")
                    .as_ref()
                    .map(|ptr| ptr.as_ref().clone())
            };

            if let Some(radio) = radio {
                radio.set_active(true);
                log::info!("Last-used signature not found, selected first signature");
                return;
            }
        }

        log::warn!("Could not find any signature to select");
    }

    pub fn connect_selection_changed<F>(&self, f: F) -> glib::SignalHandlerId
    where
        F: Fn(&Self, Option<String>) + 'static,
    {
        self.connect_local("selection-changed", false, move |values| {
            let chooser = values[0].get::<Self>().unwrap();
            let signature_id = values[1].get::<Option<String>>().unwrap();
            f(&chooser, signature_id);
            None
        })
    }

    // Edit an existing signature
    fn edit_signature(&self, signature_id: &str) {
        log::info!("Edit signature clicked: {}", signature_id);

        // Find the parent dialog and navigate to edit page
        let mut current_widget = self.parent();
        while let Some(widget) = current_widget {
            // Look for sign manually dialog
            if let Some(dialog) =
                widget.downcast_ref::<crate::sign_manually_dialog::PpsSignManuallyDialog>()
            {
                // Trigger navigation to edit page with signature ID
                dialog.navigate_to_edit_signature(signature_id);
                return;
            }
            current_widget = widget.parent();
        }

        log::warn!("Could not find parent dialog to navigate to edit page");
    }

    // Remove a signature with undo support
    fn remove_signature_with_undo(&self, signature_id: &str) {
        let imp = self.imp();
        let manager = imp.signature_manager.get().unwrap();

        // Get signature name before deletion (for toast message)
        let signature_name = manager
            .get_signature(signature_id)
            .map(|sig| sig.name.clone())
            .unwrap_or_else(|| "Signature".to_string());

        if let Err(e) = manager.mark_for_deletion(signature_id) {
            log::error!("Failed to mark signature for deletion: {}", e);
            self.show_error_dialog("Failed to remove signature", &e.to_string());
            return;
        }

        log::info!("Signature '{}' marked for deletion", signature_name);

        self.show_undo_toast(&signature_name, signature_id);
    }

    /// Show an undo toast after deletion
    fn show_undo_toast(&self, signature_name: &str, signature_id: &str) {
        let imp = self.imp();
        let manager = imp.signature_manager.get().unwrap();

        let toast = adw::Toast::builder()
            .title(format!("Removed \"{}\"", signature_name))
            .button_label("Undo")
            .timeout(5)
            .build();

        // Store signature ID for callbacks
        let id_for_undo = signature_id.to_string();
        let id_for_delete = signature_id.to_string();

        // Track whether undo was clicked
        let undo_clicked = std::rc::Rc::new(std::cell::Cell::new(false));

        // Handle undo button click
        toast.connect_button_clicked(glib::clone!(
            #[weak]
            manager,
            #[strong]
            undo_clicked,
            move |_| {
                log::info!("Undo clicked - restoring signature: {}", id_for_undo);
                undo_clicked.set(true); // Mark that undo was clicked
                if let Err(e) = manager.restore_from_deletion(&id_for_undo) {
                    log::error!("Failed to restore signature: {}", e);
                }
            }
        ));

        // Handle toast dismissal (timeout or user dismissed without undo)
        toast.connect_dismissed(glib::clone!(
            #[weak]
            manager,
            #[strong]
            undo_clicked,
            move |_| {
                // Only permanently delete if undo was NOT clicked
                if !undo_clicked.get() {
                    log::info!("Toast dismissed - permanently deleting: {}", id_for_delete);
                    if let Err(e) = manager.permanently_delete(&id_for_delete) {
                        log::error!("Failed to permanently delete signature: {}", e);
                    }
                } else {
                    log::info!("Toast dismissed after undo - skipping permanent deletion");
                }
            }
        ));

        let mut toast_shown = false;

        // Try to find ToastOverlay in parent widgets
        let mut current_widget = self.parent();
        while let Some(widget) = current_widget {
            if let Some(overlay) = widget.downcast_ref::<adw::ToastOverlay>() {
                overlay.add_toast(toast);
                toast_shown = true;
                break;
            }
            current_widget = widget.parent();
        }

        if !toast_shown {
            log::warn!("Could not find ToastOverlay - permanently deleting immediately");
            if let Err(e) = manager.permanently_delete(signature_id) {
                log::error!("Failed to permanently delete signature: {}", e);
            }
        }
    }

    fn show_error_dialog(&self, heading: &str, body: &str) {
        let dialog = adw::AlertDialog::builder()
            .heading(heading)
            .body(body)
            .build();

        dialog.add_response("ok", "OK");
        dialog.set_default_response(Some("ok"));

        if let Some(window) = self.root().and_downcast::<gtk::Window>() {
            dialog.present(Some(&window));
        }
    }
}
