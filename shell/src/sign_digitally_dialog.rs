use crate::deps::*;
use papers_document::CertificateInfo;

use std::cell::RefCell;

pub struct PpsSignatureDisplayOptions {
    pub visual_signature_path: Option<String>,
    pub show_name: bool,
    pub show_distinguished_name: bool,
    pub show_date: bool,
    pub location: Option<String>,
    pub reason: Option<String>,
    pub show_labels: bool,
}

impl PpsSignatureDisplayOptions {
    pub fn build_text_parts(&self, cert: Option<&CertificateInfo>) -> Vec<String> {
        let show_labels = self.show_labels;
        let mut text_parts = Vec::new();

        let subject_common_name = cert
            .and_then(|c| c.subject_common_name())
            .unwrap_or_default();

        if self.show_name {
            if show_labels {
                text_parts.push(
                    formatx!(
                        gettext("Digitally signed by {}"),
                        subject_common_name.as_str()
                    )
                    .expect("Wrong format in translated string"),
                );
            } else {
                text_parts.push(subject_common_name.to_string());
            }
        }

        if self.show_distinguished_name {
            let mut dn_parts: Vec<String> = Vec::new();
            if let Some(cn) = cert.and_then(|c| c.subject_common_name()) {
                if !cn.is_empty() {
                    dn_parts.push(format!("CN={}", cn));
                }
            }
            if let Some(org) = cert.and_then(|c| c.subject_organization()) {
                if !org.is_empty() {
                    dn_parts.push(format!("O={}", org));
                }
            }
            let dn = dn_parts.join(", ");
            if !dn.is_empty() {
                if show_labels {
                    text_parts.push(
                        formatx!(gettext("DN: {}"), dn.as_str())
                            .expect("Wrong format in translated string"),
                    );
                } else {
                    text_parts.push(dn);
                }
            }
        }

        if self.show_date {
            let time = glib::DateTime::now_local()
                .unwrap()
                .format_iso8601()
                .unwrap();
            if show_labels {
                text_parts.push(
                    formatx!(gettext("Date: {}"), time.as_str())
                        .expect("Wrong format in translated string"),
                );
            } else {
                text_parts.push(time.to_string());
            }
        }

        if let Some(ref loc) = self.location {
            if show_labels {
                text_parts.push(
                    formatx!(gettext("Location: {}"), loc.as_str())
                        .expect("Wrong format in translated string"),
                );
            } else {
                text_parts.push(loc.clone());
            }
        }

        if let Some(ref reason) = self.reason {
            if show_labels {
                text_parts.push(
                    formatx!(gettext("Reason: {}"), reason.as_str())
                        .expect("Wrong format in translated string"),
                );
            } else {
                text_parts.push(reason.clone());
            }
        }

        text_parts
    }
}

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
        pub(super) location_entry: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) reason_entry: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) toggle_labels: TemplateChild<adw::SwitchRow>,

        // PAGE 3: Drawing widget
        #[template_child]
        pub(super) signature_drawing_widget:
            TemplateChild<crate::signature_drawing_widget::PpsSignatureDrawingWidget>,

        // State
        pub(super) selected_signature_path: RefCell<Option<String>>,
        pub(super) selected_certificate: RefCell<Option<CertificateInfo>>,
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

            for entry in [&self.location_entry, &self.reason_entry] {
                entry.connect_changed(glib::clone!(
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
                            imp.edit_signature_chooser.refresh_signature_list();
                            imp.signature_chooser.refresh_signature_list();
                        }
                        Some("edit-visible-signature") => {
                            imp.obj().set_content_height(500);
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
            self.should_sign.replace(true);
            self.obj().close();
        }

        #[template_callback]
        fn on_choose_file_clicked(&self) {
            // TODO: Certificate import via file chooser (handled by nss-management feature).
        }

        #[template_callback]
        fn on_delete_visible_signature_clicked(&self) {
            self.signature_chooser.select_no_visible_signature();
            self.selected_signature_path.replace(None);
            self.navigation_view.pop();
        }
    }

    impl PpsSignDigitallyDialog {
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

            let name = self
                .selected_certificate
                .borrow()
                .as_ref()
                .and_then(|cert| cert.subject_common_name())
                .map(|s| s.to_string())
                .unwrap_or_else(|| gettext("My Signature"));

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

        pub(super) fn update_preview(&self) {
            let preview_box = &self.edit_signature_preview;
            preview_box.set_size_request(-1, 120);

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
                let placeholder = gtk::Box::builder()
                    .width_request(image_width)
                    .height_request(image_height)
                    .build();
                preview_box.append(&placeholder);
            }

            let cert_borrow = self.selected_certificate.borrow();
            let opts = self.obj().display_options();
            let text_parts = opts.build_text_parts(cert_borrow.as_ref());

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
        document: &papers_document::Document,
    ) -> Self {
        let dialog: Self = glib::Object::builder().build();

        dialog.imp().document.replace(Some(document.clone()));

        dialog
            .imp()
            .signature_chooser
            .set_signature_manager(Some(signature_manager.clone()));

        dialog
            .imp()
            .edit_signature_chooser
            .set_signature_manager(Some(signature_manager.clone()));

        if let Some(cert) = certificates.first() {
            dialog
                .imp()
                .selected_certificate
                .replace(Some(cert.clone()));
        }

        dialog
    }

    pub fn selected_certificate(&self) -> Option<CertificateInfo> {
        self.imp().selected_certificate.borrow().clone()
    }

    pub fn selected_signature_path(&self) -> Option<String> {
        self.imp().selected_signature_path.borrow().clone()
    }

    pub fn should_sign(&self) -> bool {
        *self.imp().should_sign.borrow()
    }

    pub fn toast_overlay(&self) -> &adw::ToastOverlay {
        &self.imp().toast_overlay
    }

    pub fn navigate_to_edit_visible_signature(&self) {
        let imp = self.imp();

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

    pub fn display_options(&self) -> PpsSignatureDisplayOptions {
        let imp = self.imp();
        PpsSignatureDisplayOptions {
            visual_signature_path: imp.selected_signature_path.borrow().clone(),
            show_name: imp.toggle_name.is_active(),
            show_distinguished_name: imp.toggle_distinguished_name.is_active(),
            show_date: imp.toggle_date.is_active(),
            location: {
                let t = imp.location_entry.text().to_string();
                if t.is_empty() {
                    None
                } else {
                    Some(t)
                }
            },
            reason: {
                let t = imp.reason_entry.text().to_string();
                if t.is_empty() {
                    None
                } else {
                    Some(t)
                }
            },
            show_labels: imp.toggle_labels.is_active(),
        }
    }
}
