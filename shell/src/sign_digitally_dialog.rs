use crate::deps::*;
use papers_document::{CertificateInfo, SigningCertificateInfo};

use std::cell::RefCell;
use std::path::PathBuf;

mod imp {
    use super::*;

    #[derive(Debug, Default, CompositeTemplate)]
    #[template(resource = "/org/gnome/papers/ui/sign-digitally-dialog.ui")]
    pub struct PpsSignDigitallyDialog {
        // PAGE 1: Main selection page
        #[template_child]
        pub(super) navigation_view: TemplateChild<adw::NavigationView>,
        #[template_child]
        pub(super) toast_overlay: TemplateChild<adw::ToastOverlay>,
        #[template_child]
        pub(super) signature_chooser:
            TemplateChild<crate::visual_signature_chooser::PpsVisualSignatureChooser>,
        #[template_child]
        pub(super) certificate_list: TemplateChild<gtk::ListBox>,
        #[template_child]
        sign_document_button: TemplateChild<gtk::Button>,

        // PAGE 2: Edit Visible Signature
        #[template_child]
        pub(super) edit_signature_preview: TemplateChild<gtk::Box>,
        #[template_child]
        pub(super) edit_signature_chooser:
            TemplateChild<crate::visual_signature_chooser::PpsVisualSignatureChooser>,
        #[template_child]
        pub(super) toggle_name: TemplateChild<adw::SwitchRow>,
        #[template_child]
        pub(super) toggle_distinguished_name: TemplateChild<adw::SwitchRow>,
        #[template_child]
        pub(super) toggle_date: TemplateChild<adw::SwitchRow>,
        #[template_child]
        pub(super) toggle_location: TemplateChild<adw::SwitchRow>,
        #[template_child]
        pub(super) toggle_reason: TemplateChild<adw::SwitchRow>,
        #[template_child]
        pub(super) toggle_labels: TemplateChild<adw::SwitchRow>,

        // PAGE 3: Drawing widget
        #[template_child]
        pub(super) signature_drawing_widget:
            TemplateChild<crate::signature_drawing_widget::PpsSignatureDrawingWidget>,

        // State
        pub(super) selected_signature_path: RefCell<Option<String>>,
        pub(super) selected_certificate: RefCell<Option<CertificateInfo>>,
        pub(super) certificate_radio_group: RefCell<Option<gtk::CheckButton>>,
        pub(super) selected_nss_db_path: RefCell<Option<PathBuf>>,
        pub(super) selected_nss_nickname: RefCell<Option<String>>,
        pub(super) selected_nss_common_name: RefCell<Option<String>>,
        pub(super) selected_nss_subject_dn: RefCell<Option<String>>,
        pub(super) editing_signature_id: RefCell<Option<String>>,
        pub(super) auto_save_timeout_id: RefCell<Option<glib::SourceId>>,
        pub(super) should_sign: RefCell<bool>,
        pub(super) document: RefCell<Option<papers_document::Document>>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsSignDigitallyDialog {
        const NAME: &'static str = "PpsSignDigitallyDialog";
        type Type = super::PpsSignDigitallyDialog;
        type ParentType = adw::Dialog;

        fn class_init(klass: &mut Self::Class) {
            klass.bind_template();
            klass.bind_template_callbacks();
        }

        fn instance_init(obj: &InitializingObject<Self>) {
            obj.init_template();
        }
    }

    impl ObjectImpl for PpsSignDigitallyDialog {
        fn constructed(&self) {
            self.parent_constructed();

            // Connect to signature selection changes
            self.signature_chooser
                .connect_selection_changed(glib::clone!(
                    #[weak(rename_to = dialog)]
                    self,
                    move |_, signature_id| {
                        if let Some(sig_id) = signature_id {
                            let manager = dialog.signature_chooser.signature_manager();
                            if let Some(manager) = manager {
                                if let Some(path) = manager.get_signature_path(&sig_id) {
                                    dialog
                                        .selected_signature_path
                                        .replace(Some(path.to_string_lossy().to_string()));
                                }
                            }
                        } else {
                            dialog.selected_signature_path.replace(None);
                        }
                    }
                ));

            // Connect signature_chooser "edit-signature" → navigate to edit-visible-signature page
            self.signature_chooser.connect_local(
                "edit-signature",
                false,
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    #[upgrade_or]
                    None,
                    move |_values| {
                        imp.obj().navigate_to_edit_visible_signature();
                        None
                    }
                ),
            );

            // Connect edit_signature_chooser "edit-signature" → navigate to new-signature page
            self.edit_signature_chooser.connect_local(
                "edit-signature",
                false,
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    #[upgrade_or]
                    None,
                    move |values| {
                        let sig_id = values[1].get::<String>().unwrap_or_default();
                        imp.obj().navigate_to_edit_signature(&sig_id);
                        None
                    }
                ),
            );

            // Connect toggle changes to preview update
            for toggle in [
                &self.toggle_name,
                &self.toggle_distinguished_name,
                &self.toggle_date,
                &self.toggle_location,
                &self.toggle_reason,
                &self.toggle_labels,
            ] {
                toggle.connect_active_notify(glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    move |_| {
                        imp.update_preview();
                    }
                ));
            }

            // Connect edit page signature chooser selection changes to preview update
            self.edit_signature_chooser
                .connect_selection_changed(glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    move |_, _| {
                        imp.update_preview();
                    }
                ));

            // Reset form when navigating to new-signature page
            self.navigation_view.connect_pushed(glib::clone!(
                #[weak(rename_to = imp)]
                self,
                move |nav_view| {
                    if let Some(page) = nav_view.visible_page() {
                        if page.tag().as_deref() == Some("new-signature")
                            && imp.editing_signature_id.borrow().is_none()
                        {
                            imp.reset_new_signature_form();
                        } else if page.tag().as_deref() == Some("edit-visible-signature") {
                            imp.obj().set_content_height(700);
                            imp.update_preview();
                        }
                    }
                }
            ));

            // Handle navigation away from pages
            self.navigation_view.connect_popped(glib::clone!(
                #[weak(rename_to = imp)]
                self,
                move |_nav_view, page| {
                    match page.tag().as_deref() {
                        Some("new-signature") => {
                            imp.cancel_auto_save_timeout();
                            imp.reset_new_signature_form();
                            // Refresh both choosers after editing a signature
                            imp.edit_signature_chooser.refresh_signature_list();
                            imp.signature_chooser.refresh_signature_list();
                        }
                        Some("edit-visible-signature") => {
                            imp.obj().set_content_height(500);
                            // Sync selection from edit page back to main page
                            if let Some(sig_id) = imp.edit_signature_chooser.selected_signature() {
                                imp.signature_chooser
                                    .set_selected_signature(Some(sig_id.clone()));
                                let manager = imp.signature_chooser.signature_manager();
                                if let Some(manager) = manager {
                                    if let Some(path) = manager.get_signature_path(&sig_id) {
                                        imp.selected_signature_path
                                            .replace(Some(path.to_string_lossy().to_string()));
                                    }
                                }
                            } else {
                                imp.signature_chooser.select_no_visible_signature();
                                imp.selected_signature_path.replace(None);
                            }
                        }
                        _ => {}
                    }
                }
            ));

            // Connect to stroke-completed signal for auto-save (without auto-close)
            self.signature_drawing_widget.connect_local(
                "stroke-completed",
                false,
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    #[upgrade_or]
                    None,
                    move |_values| {
                        imp.schedule_auto_save();
                        None
                    }
                ),
            );

            // Connect to upload-completed signal for immediate auto-save (without auto-close)
            self.signature_drawing_widget.connect_local(
                "upload-completed",
                false,
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    #[upgrade_or]
                    None,
                    move |_values| {
                        imp.cancel_auto_save_timeout();
                        imp.auto_save_signature();
                        None
                    }
                ),
            );
        }
    }

    impl WidgetImpl for PpsSignDigitallyDialog {}
    impl AdwDialogImpl for PpsSignDigitallyDialog {}

    #[gtk::template_callbacks]
    impl PpsSignDigitallyDialog {
        #[template_callback]
        fn on_sign_document_clicked(&self) {
            // Mark that user wants to sign
            self.should_sign.replace(true);
            self.obj().close();
        }

        #[template_callback]
        fn on_delete_visible_signature_clicked(&self) {
            // Deselect the visible signature and go back to main page
            self.signature_chooser.select_no_visible_signature();
            self.selected_signature_path.replace(None);
            self.navigation_view.pop();
        }
    }

    impl PpsSignDigitallyDialog {
        // Schedule auto-save after 1 second delay (without auto-close)
        fn schedule_auto_save(&self) {
            self.cancel_auto_save_timeout();

            let timeout_id = glib::timeout_add_local_once(
                std::time::Duration::from_secs(1),
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    move || {
                        imp.auto_save_timeout_id.take();
                        imp.auto_save_signature();
                    }
                ),
            );

            self.auto_save_timeout_id.replace(Some(timeout_id));
        }

        fn cancel_auto_save_timeout(&self) {
            if let Some(timeout_id) = self.auto_save_timeout_id.take() {
                timeout_id.remove();
            }
        }

        fn auto_save_signature(&self) {
            let widget = self.signature_drawing_widget.get();

            if !widget.has_signature() {
                log::debug!("Auto-save: No signature content, skipping");
                return;
            }

            let Some(manager) = self.signature_chooser.signature_manager() else {
                log::error!("Auto-save: No signature manager");
                return;
            };

            // Use certificate's subject common name as the signature name
            let name = self
                .selected_certificate
                .borrow()
                .as_ref()
                .and_then(|cert| cert.subject_common_name())
                .map(|s| s.to_string())
                .or_else(|| self.selected_nss_common_name.borrow().clone())
                .unwrap_or_else(|| "My Signature".to_string());

            let pixbuf = match widget.get_pixbuf() {
                Ok(p) => p,
                Err(e) => {
                    log::error!("Auto-save: Failed to generate signature: {}", e);
                    return;
                }
            };

            let editing_id = self.editing_signature_id.borrow().clone();
            let result = if let Some(ref editing_id) = editing_id {
                manager
                    .update_signature(editing_id, &name, &pixbuf)
                    .map(|_| log::info!("Auto-save: Updated signature: {} ({})", name, editing_id))
                    .map_err(|e| format!("Failed to update signature: {}", e))
            } else {
                manager
                    .add_signature(&name, &pixbuf)
                    .map(|id| log::info!("Auto-save: Saved signature: {} ({})", name, id))
                    .map_err(|e| format!("Failed to save signature: {}", e))
            };

            match result {
                Ok(_) => {
                    self.signature_chooser.refresh_signature_list();
                }
                Err(e) => {
                    log::error!("Auto-save failed: {}", e);
                    let toast = adw::Toast::new(&e);
                    self.toast_overlay.add_toast(toast);
                }
            }
        }

        fn update_preview(&self) {
            let preview_box = &self.edit_signature_preview;
            preview_box.set_size_request(-1, 120);

            // Clear existing preview content
            while let Some(child) = preview_box.first_child() {
                preview_box.remove(&child);
            }

            let image_width = 120;
            let image_height = 100;

            if let Some(sig_id) = self.edit_signature_chooser.selected_signature() {
                let manager = self.edit_signature_chooser.signature_manager();
                if let Some(manager) = manager {
                    if let Some(image_path) = manager.get_signature_path(&sig_id) {
                        if let Ok(pixbuf) = gdk::gdk_pixbuf::Pixbuf::from_file(&image_path) {
                            let scale = image_height as f64 / pixbuf.height().max(1) as f64;
                            let target_width =
                                (pixbuf.width() as f64 * scale).min(image_width as f64) as i32;
                            let scaled = pixbuf.scale_simple(
                                target_width,
                                image_height,
                                gdk::gdk_pixbuf::InterpType::Bilinear,
                            );
                            if let Some(scaled) = scaled {
                                let texture = gdk::Texture::for_pixbuf(&scaled);
                                let picture = gtk::Picture::for_paintable(&texture);
                                picture.set_size_request(image_width, image_height);
                                picture.set_content_fit(gtk::ContentFit::Contain);
                                preview_box.append(&picture);
                            }
                        }
                    }
                }
            } else {
                // Empty placeholder to keep text position consistent
                let placeholder = gtk::Box::builder()
                    .width_request(image_width)
                    .height_request(image_height)
                    .build();
                preview_box.append(&placeholder);
            }

            // Compose text preview based on toggle states
            let show_labels = self.toggle_labels.is_active();
            let mut text_parts = Vec::new();

            // Get certificate name from either smart card cert or NSS cert
            let cert_name = self
                .selected_certificate
                .borrow()
                .as_ref()
                .and_then(|cert| cert.subject_common_name())
                .map(|s| s.to_string())
                .or_else(|| self.selected_nss_common_name.borrow().clone())
                .unwrap_or_else(|| "Signer Name".to_string());

            if self.toggle_name.is_active() {
                if show_labels {
                    text_parts.push(
                        formatx!(gettext("Digitally signed by {}"), cert_name.as_str())
                            .expect("Wrong format in translated string"),
                    );
                } else {
                    text_parts.push(cert_name.clone());
                }
            }

            if self.toggle_distinguished_name.is_active() {
                let (cn, org) = if let Some(cert) = self.selected_certificate.borrow().as_ref() {
                    (
                        cert.subject_common_name().unwrap_or_default().to_string(),
                        cert.subject_organization().unwrap_or_default().to_string(),
                    )
                } else {
                    let cn = self
                        .selected_nss_common_name
                        .borrow()
                        .clone()
                        .unwrap_or_default();
                    let org = self
                        .selected_nss_subject_dn
                        .borrow()
                        .as_deref()
                        .map(papers_document::organization_from_dn)
                        .unwrap_or_default();
                    (cn, org)
                };
                let dn = if org.is_empty() {
                    cn.to_string()
                } else {
                    format!("CN={}, O={}", cn, org)
                };
                if show_labels {
                    text_parts.push(
                        formatx!(gettext("DN: {}"), dn.as_str())
                            .expect("Wrong format in translated string"),
                    );
                } else {
                    text_parts.push(dn);
                }
            }

            if self.toggle_date.is_active() {
                let time = glib::DateTime::now_local()
                    .map(|dt| dt.format("%d.%m.%Y, %H:%M:%S %Z").unwrap_or_default())
                    .unwrap_or_default();
                if show_labels {
                    text_parts.push(
                        formatx!(gettext("Date: {}"), time.as_str())
                            .expect("Wrong format in translated string"),
                    );
                } else {
                    text_parts.push(time.to_string());
                }
            }

            if self.toggle_location.is_active() && show_labels {
                text_parts.push(gettext("Location:").to_string());
            }

            if self.toggle_reason.is_active() && show_labels {
                text_parts.push(gettext("Reason:").to_string());
            }

            if !text_parts.is_empty() {
                let text_box = gtk::Box::builder()
                    .orientation(gtk::Orientation::Vertical)
                    .spacing(4)
                    .valign(gtk::Align::Center)
                    .hexpand(true)
                    .margin_top(12)
                    .margin_bottom(12)
                    .margin_start(12)
                    .margin_end(12)
                    .build();

                for part in &text_parts {
                    let label = gtk::Label::builder()
                        .label(part)
                        .halign(gtk::Align::Start)
                        .wrap(true)
                        .build();
                    label.add_css_class("bold");
                    text_box.append(&label);
                }

                preview_box.append(&text_box);
            }
        }

        fn reset_new_signature_form(&self) {
            self.signature_drawing_widget.reset();
            *self.editing_signature_id.borrow_mut() = None;
        }

        pub(super) fn load_signature_for_editing(&self, id: &str) -> Result<(), String> {
            let manager = self
                .signature_chooser
                .signature_manager()
                .ok_or_else(|| "No signature manager".to_string())?;

            let _sig = manager
                .get_signature(id)
                .ok_or_else(|| "Signature not found".to_string())?;

            if let Some(image_path) = manager.get_signature_path(id) {
                if let Ok(pixbuf) = gdk::gdk_pixbuf::Pixbuf::from_file(&image_path) {
                    self.signature_drawing_widget.load_signature(pixbuf)?;
                } else {
                    return Err("Failed to load signature image".to_string());
                }
            } else {
                return Err("Signature file not found".to_string());
            }

            Ok(())
        }
    }
}

glib::wrapper! {
    pub struct PpsSignDigitallyDialog(ObjectSubclass<imp::PpsSignDigitallyDialog>)
        @extends gtk::Widget, adw::Dialog,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget;
}

impl PpsSignDigitallyDialog {
    pub fn new(
        signature_manager: &crate::signature_manager::PpsSignatureManager,
        certificates: &[CertificateInfo],
        nss_certs: &[(
            crate::nss_utils::NssDatabaseInfo,
            Vec<SigningCertificateInfo>,
        )],
        document: &papers_document::Document,
    ) -> Self {
        let dialog: Self = glib::Object::builder().build();

        dialog.imp().document.replace(Some(document.clone()));

        dialog
            .imp()
            .signature_chooser
            .set_signature_manager(Some(signature_manager.clone()));

        // Set up the edit page's signature chooser (without details)
        dialog
            .imp()
            .edit_signature_chooser
            .set_signature_manager(Some(signature_manager.clone()));

        dialog.set_certificates(certificates, nss_certs);

        dialog
    }

    /// Populate certificate list
    pub fn set_certificates(
        &self,
        certificates: &[CertificateInfo],
        nss_certs: &[(
            crate::nss_utils::NssDatabaseInfo,
            Vec<SigningCertificateInfo>,
        )],
    ) {
        let imp = self.imp();
        let list_box = &imp.certificate_list;

        // Clear existing rows
        while let Some(row) = list_box.row_at_index(0) {
            list_box.remove(&row);
        }

        // Reset radio group
        imp.certificate_radio_group.replace(None);

        // First, add certificates from parameters (smart cards, P11-KIT, etc.)
        for (index, cert) in certificates.iter().enumerate() {
            let row = adw::ActionRow::builder()
                .title(cert.id().unwrap_or_default())
                .subtitle(cert.subject_common_name().unwrap_or_default())
                .build();

            let check_button = self.create_radio_button();
            row.add_prefix(&check_button);
            row.set_activatable_widget(Some(&check_button));

            // Connect toggled signal
            let cert_clone = cert.clone();
            check_button.connect_toggled(glib::clone!(
                #[weak(rename_to = dialog)]
                self,
                move |button| {
                    if button.is_active() {
                        dialog
                            .imp()
                            .selected_certificate
                            .replace(Some(cert_clone.clone()));
                        // Clear NSS state since a smart card cert is selected
                        dialog.imp().selected_nss_db_path.replace(None);
                        dialog.imp().selected_nss_nickname.replace(None);
                    }
                }
            ));

            // Select the first certificate by default
            if index == 0 {
                check_button.set_active(true);
            }

            list_box.insert(&row, -1);
        }

        self.add_nss_certificates(nss_certs);

        self.add_choose_file_row();
    }

    // Helper function to create and setup a radio button for certificate rows
    fn create_radio_button(&self) -> gtk::CheckButton {
        let imp = self.imp();
        let check_button = gtk::CheckButton::builder()
            .valign(gtk::Align::Center)
            .build();

        // Set up radio group
        let group = imp.certificate_radio_group.borrow();
        if let Some(first) = group.as_ref() {
            check_button.set_group(Some(first));
        } else {
            drop(group);
            imp.certificate_radio_group
                .replace(Some(check_button.clone()));
        }

        check_button
    }

    // Add NSS signing certificates to the list
    fn add_nss_certificates(
        &self,
        nss_certs: &[(
            crate::nss_utils::NssDatabaseInfo,
            Vec<SigningCertificateInfo>,
        )],
    ) {
        use crate::nss_utils;

        let imp = self.imp();
        let list_box = &imp.certificate_list;

        for (db_info, certs) in nss_certs {
            let db_name = if let Some(ref profile) = db_info.profile_name {
                format!("{} - {}", db_info.name, profile)
            } else {
                db_info.name.clone()
            };

            for cert in certs {
                let title = if cert.subject_common_name.is_empty() {
                    cert.nickname.clone()
                } else {
                    cert.subject_common_name.clone()
                };

                let row = adw::ActionRow::builder()
                    .title(&title)
                    .subtitle(&db_name)
                    .build();

                let check_button = self.create_radio_button();
                row.add_prefix(&check_button);
                row.set_activatable_widget(Some(&check_button));

                let db_path = db_info.path.clone();
                let nickname = cert.nickname.clone();
                let common_name = cert.subject_common_name.clone();
                let subject_dn = cert.subject_dn.clone();
                check_button.connect_toggled(glib::clone!(
                    #[weak(rename_to = dialog)]
                    self,
                    move |button| {
                        if button.is_active() {
                            log::info!(
                                "Selected NSS certificate: {} from {}",
                                nickname,
                                db_path.display()
                            );
                            dialog
                                .imp()
                                .selected_nss_db_path
                                .replace(Some(db_path.clone()));
                            dialog
                                .imp()
                                .selected_nss_nickname
                                .replace(Some(nickname.clone()));
                            dialog
                                .imp()
                                .selected_nss_common_name
                                .replace(Some(common_name.clone()));
                            dialog
                                .imp()
                                .selected_nss_subject_dn
                                .replace(Some(subject_dn.clone()));
                            // Clear smart card cert selection
                            dialog.imp().selected_certificate.replace(None);
                        }
                    }
                ));

                // Select the first NSS cert by default if no smart card certs exist
                if list_box.row_at_index(0).is_none() {
                    check_button.set_active(true);
                }

                // Add delete button only for certificates in Papers' database
                let papers_db = nss_utils::get_papers_nss_database();
                if db_info.path == papers_db {
                    let delete_button = gtk::Button::builder()
                        .icon_name("user-trash-symbolic")
                        .valign(gtk::Align::Center)
                        .css_classes(vec!["flat", "circular"])
                        .tooltip_text("Delete certificate")
                        .build();

                    let del_nickname = cert.nickname.clone();
                    let del_db_path = db_info.path.clone();
                    delete_button.connect_clicked(glib::clone!(
                        #[weak(rename_to = dialog)]
                        self,
                        move |_| {
                            dialog.delete_certificate(&del_nickname, &del_db_path);
                        }
                    ));

                    row.add_suffix(&delete_button);
                }

                list_box.insert(&row, -1);
            }
        }
    }

    // Add the "Choose File" row for manually adding a certificate
    fn add_choose_file_row(&self) {
        let list_box = &self.imp().certificate_list;

        let row = adw::ActionRow::builder()
            .title(gettext("Choose File"))
            .subtitle(gettext("Manually add a certificate file"))
            .build();

        let choose_button = gtk::Button::builder()
            .label(gettext("Choose"))
            .valign(gtk::Align::Center)
            .build();

        choose_button.connect_clicked(glib::clone!(
            #[weak(rename_to = dialog)]
            self,
            move |_| {
                dialog.on_choose_certificate_file();
            }
        ));

        row.add_suffix(&choose_button);
        list_box.insert(&row, -1);
    }

    fn on_choose_certificate_file(&self) {
        let file_dialog = gtk::FileDialog::builder()
            .title(gettext("Choose Certificate File"))
            .modal(true)
            .build();

        // Set up file filter for PKCS#12 files
        let filter = gtk::FileFilter::new();
        filter.add_pattern("*.p12");
        filter.add_pattern("*.pfx");
        filter.add_pattern("*.P12");
        filter.add_pattern("*.PFX");
        filter.set_name(Some(&gettext("Certificate files (*.p12, *.pfx)")));

        let filters = gio::ListStore::new::<gtk::FileFilter>();
        filters.append(&filter);
        file_dialog.set_filters(Some(&filters));

        let parent_window = self.root().and_downcast::<gtk::Window>();

        file_dialog.open(
            parent_window.as_ref(),
            gio::Cancellable::NONE,
            glib::clone!(
                #[weak(rename_to = dialog)]
                self,
                move |result| {
                    if let Ok(file) = result {
                        if let Some(path) = file.path() {
                            dialog.show_password_dialog(path);
                        }
                    }
                }
            ),
        );
    }

    // Show password dialog after file selection
    fn show_password_dialog(&self, cert_path: std::path::PathBuf) {
        let password_entry = gtk::PasswordEntry::builder()
            .placeholder_text(gettext("Certificate password"))
            .show_peek_icon(true)
            .activates_default(true)
            .build();

        let dialog = adw::AlertDialog::builder()
            .heading(gettext("Enter Certificate Password"))
            .body(gettext("Enter the password to unlock the certificate file"))
            .default_response("import")
            .close_response("cancel")
            .extra_child(&password_entry)
            .build();

        dialog.add_response("cancel", &gettext("_Cancel"));
        dialog.add_response("import", &gettext("_Import"));
        dialog.set_response_appearance("import", adw::ResponseAppearance::Suggested);
        dialog.set_response_enabled("import", false);

        // Enable import button only when password is entered
        password_entry.connect_changed(glib::clone!(
            #[weak]
            dialog,
            move |entry| {
                dialog.set_response_enabled("import", !entry.text().is_empty());
            }
        ));

        let cert_path_clone = cert_path.clone();
        dialog.choose(
            self.root().and_downcast_ref::<gtk::Window>(),
            gio::Cancellable::NONE,
            glib::clone!(
                #[weak(rename_to = sign_dialog)]
                self,
                move |response| {
                    if response == "import" {
                        let password = password_entry.text().to_string();
                        sign_dialog.import_certificate(cert_path_clone.clone(), password);
                    }
                }
            ),
        );
    }

    // Import certificate to Papers' NSS database
    fn import_certificate(&self, cert_path: std::path::PathBuf, password: String) {
        use crate::nss_utils;

        let imp = self.imp();

        // Get Papers' NSS database path
        let papers_nss_db = nss_utils::get_papers_nss_database();

        // Ensure the database directory exists
        if let Some(parent) = papers_nss_db.parent() {
            if let Err(e) = std::fs::create_dir_all(parent) {
                log::error!("Failed to create Papers NSS directory: {}", e);
                let toast = adw::Toast::new(&gettext("Failed to create certificate storage"));
                imp.toast_overlay.add_toast(toast);
                return;
            }
        }

        // Initialize NSS database if it doesn't exist
        if !papers_nss_db.join("cert9.db").exists() {
            if let Err(e) = nss_utils::initialize_nss_database(&papers_nss_db) {
                log::error!("Failed to initialize NSS database: {}", e);
                let toast = adw::Toast::new(&gettext("Failed to initialize certificate storage"));
                imp.toast_overlay.add_toast(toast);
                return;
            }
        }

        // Run import in background
        let toast_overlay = imp.toast_overlay.clone();
        glib::spawn_future_local(glib::clone!(
            #[weak(rename_to = dialog)]
            self,
            async move {
                let db_path = papers_nss_db.clone();
                let result = gio::spawn_blocking(move || {
                    nss_utils::import_certificate(&cert_path, &db_path, &password)
                })
                .await;

                match result {
                    Ok(Ok(())) => {
                        let toast = adw::Toast::new(&gettext("Certificate imported successfully"));
                        toast_overlay.add_toast(toast);
                        dialog.refresh_nss_certificates();
                    }
                    Ok(Err(e)) => {
                        log::error!("Failed to import certificate: {}", e);
                        let toast = adw::Toast::new(&e);
                        toast_overlay.add_toast(toast);
                    }
                    Err(e) => {
                        log::error!("Import task failed: {:?}", e);
                        let toast = adw::Toast::new(&gettext("Failed to import certificate"));
                        toast_overlay.add_toast(toast);
                    }
                }
            }
        ));
    }

    // Delete a certificate from Papers' NSS database
    fn delete_certificate(&self, nickname: &str, db_path: &std::path::Path) {
        use crate::nss_utils;

        let imp = self.imp();

        // Show confirmation dialog
        let dialog = adw::AlertDialog::builder()
            .heading(gettext("Delete Certificate?"))
            .body(
                formatx!(
                    gettext("Are you sure you want to delete the certificate \"{}\"? This action cannot be undone."),
                    nickname
                )
                .expect("Wrong format in translated string"),
            )
            .default_response("cancel")
            .close_response("cancel")
            .build();

        dialog.add_response("cancel", &gettext("_Cancel"));
        dialog.add_response("delete", &gettext("_Delete"));
        dialog.set_response_appearance("delete", adw::ResponseAppearance::Destructive);

        let nickname_clone = nickname.to_string();
        let db_path_clone = db_path.to_path_buf();
        let toast_overlay = imp.toast_overlay.clone();

        dialog.choose(
            self.root().and_downcast_ref::<gtk::Window>(),
            gio::Cancellable::NONE,
            move |response| {
                if response == "delete" {
                    // Run deletion in background
                    glib::spawn_future_local(async move {
                        let nickname = nickname_clone.clone();
                        let db_path = db_path_clone.clone();

                        let result = gio::spawn_blocking(move || {
                            nss_utils::delete_certificate(&db_path, &nickname)
                        })
                        .await;

                        match result {
                            Ok(Ok(())) => {
                                let toast = adw::Toast::new(&gettext(
                                    "Certificate deleted. Please reopen this dialog to refresh the list.",
                                ));
                                toast_overlay.add_toast(toast);
                            }
                            Ok(Err(e)) => {
                                log::error!("Failed to delete certificate: {}", e);
                                let toast = adw::Toast::new(&e);
                                toast_overlay.add_toast(toast);
                            }
                            Err(e) => {
                                log::error!("Delete task failed: {:?}", e);
                                let toast = adw::Toast::new(&gettext("Failed to delete certificate"));
                                toast_overlay.add_toast(toast);
                            }
                        }
                    });
                }
            },
        );
    }

    // Get the selected certificate
    pub fn selected_certificate(&self) -> Option<CertificateInfo> {
        self.imp().selected_certificate.borrow().clone()
    }

    // Get the path to the selected visual signature image
    pub fn selected_signature_path(&self) -> Option<String> {
        self.imp().selected_signature_path.borrow().clone()
    }

    // Check if user clicked Sign Document
    pub fn should_sign(&self) -> bool {
        *self.imp().should_sign.borrow()
    }

    // Get the NSS database path if an NSS certificate was selected
    pub fn selected_nss_db_path(&self) -> Option<PathBuf> {
        self.imp().selected_nss_db_path.borrow().clone()
    }

    // Get the NSS certificate nickname if an NSS certificate was selected
    pub fn selected_nss_nickname(&self) -> Option<String> {
        self.imp().selected_nss_nickname.borrow().clone()
    }

    pub fn toast_overlay(&self) -> &adw::ToastOverlay {
        &self.imp().toast_overlay
    }

    pub fn navigate_to_edit_visible_signature(&self) {
        let imp = self.imp();

        // Sync selected signature from main page to edit page
        if let Some(sig_id) = imp.signature_chooser.selected_signature() {
            imp.edit_signature_chooser
                .set_selected_signature(Some(sig_id));
        }

        imp.navigation_view.push_by_tag("edit-visible-signature");
    }

    pub fn navigate_to_edit_signature(&self, signature_id: &str) {
        let imp = self.imp();

        *imp.editing_signature_id.borrow_mut() = Some(signature_id.to_string());

        if let Err(e) = imp.load_signature_for_editing(signature_id) {
            log::error!("Failed to load signature for editing: {}", e);
            *imp.editing_signature_id.borrow_mut() = None;
            return;
        }

        imp.navigation_view.push_by_tag("new-signature");
    }

    pub fn toggle_name_active(&self) -> bool {
        self.imp().toggle_name.is_active()
    }

    pub fn toggle_distinguished_name_active(&self) -> bool {
        self.imp().toggle_distinguished_name.is_active()
    }

    pub fn toggle_date_active(&self) -> bool {
        self.imp().toggle_date.is_active()
    }

    pub fn toggle_location_active(&self) -> bool {
        self.imp().toggle_location.is_active()
    }

    pub fn toggle_reason_active(&self) -> bool {
        self.imp().toggle_reason.is_active()
    }

    pub fn toggle_labels_active(&self) -> bool {
        self.imp().toggle_labels.is_active()
    }

    // Refresh NSS certificates after import
    fn refresh_nss_certificates(&self) {
        let imp = self.imp();

        let nss_databases = crate::nss_utils::discover_nss_databases();
        let mut nss_signing_certs = Vec::new();

        for db_info in &nss_databases {
            let db_certs = papers_document::get_signing_certificates(&db_info.path);
            if !db_certs.is_empty() {
                nss_signing_certs.push((db_info.clone(), db_certs));
            }
        }

        // Rebuild the certificate list
        let list_box = &imp.certificate_list;
        while let Some(row) = list_box.row_at_index(0) {
            list_box.remove(&row);
        }
        imp.certificate_radio_group.replace(None);

        self.add_nss_certificates(&nss_signing_certs);
        self.add_choose_file_row();
    }
}
