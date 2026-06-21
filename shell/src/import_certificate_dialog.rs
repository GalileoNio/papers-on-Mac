use crate::deps::*;
use crate::nss_utils::{self, NssDatabaseInfo};
use std::cell::Cell;
use std::path::PathBuf;

mod imp {
    use super::*;

    #[derive(Debug, Default, CompositeTemplate)]
    #[template(resource = "/org/gnome/papers/ui/import-certificate-dialog.ui")]
    pub struct PpsImportCertificateDialog {
        // Template children
        #[template_child]
        pub(super) toast_overlay: TemplateChild<adw::ToastOverlay>,
        #[template_child]
        pub(super) main_stack: TemplateChild<gtk::Stack>,
        #[template_child]
        pub(super) certificate_file_row: TemplateChild<adw::ActionRow>,
        #[template_child]
        pub(super) password_entry: TemplateChild<adw::PasswordEntryRow>,
        #[template_child]
        pub(super) database_list: TemplateChild<gtk::ListBox>,
        #[template_child]
        pub(super) import_button: TemplateChild<gtk::Button>,
        #[template_child]
        pub(super) progress_spinner: TemplateChild<gtk::Spinner>,
        #[template_child]
        pub(super) progress_label: TemplateChild<gtk::Label>,
        #[template_child]
        pub(super) success_details_label: TemplateChild<gtk::Label>,
        #[template_child]
        pub(super) error_details_label: TemplateChild<gtk::Label>,

        // State
        pub(super) selected_file: RefCell<Option<PathBuf>>,
        pub(super) selected_database: RefCell<Option<NssDatabaseInfo>>,
        pub(super) database_radio_group: RefCell<Option<gtk::CheckButton>>,
        pub(super) import_successful: Cell<bool>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsImportCertificateDialog {
        const NAME: &'static str = "PpsImportCertificateDialog";
        type Type = super::PpsImportCertificateDialog;
        type ParentType = adw::Dialog;

        fn class_init(klass: &mut Self::Class) {
            klass.bind_template();
            klass.bind_template_callbacks();
        }

        fn instance_init(obj: &InitializingObject<Self>) {
            obj.init_template();
        }
    }

    impl ObjectImpl for PpsImportCertificateDialog {
        fn signals() -> &'static [glib::subclass::Signal] {
            static SIGNALS: OnceLock<Vec<glib::subclass::Signal>> = OnceLock::new();
            SIGNALS.get_or_init(|| {
                vec![
                    glib::subclass::Signal::builder("import-completed")
                        .param_types([bool::static_type()])
                        .build(),
                ]
            })
        }

        fn constructed(&self) {
            self.parent_constructed();
            self.populate_database_list();
        }
    }

    impl WidgetImpl for PpsImportCertificateDialog {}
    impl AdwDialogImpl for PpsImportCertificateDialog {}

    #[gtk::template_callbacks]
    impl PpsImportCertificateDialog {
        #[template_callback]
        fn on_choose_certificate_file(&self) {
            let dialog = gtk::FileDialog::builder()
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
            dialog.set_filters(Some(&filters));

            let parent_window = self.obj().root().and_downcast::<gtk::Window>();

            dialog.open(
                parent_window.as_ref(),
                gio::Cancellable::NONE,
                glib::clone!(
                    #[weak(rename_to = imp)]
                    self,
                    move |result| {
                        imp.handle_file_chosen(result);
                    }
                ),
            );
        }

        #[template_callback]
        fn on_form_changed(&self) {
            self.update_import_button_sensitivity();
        }

        #[template_callback]
        fn on_import_clicked(&self) {
            self.start_import();
        }

        #[template_callback]
        fn on_close_clicked(&self) {
            self.obj().close();
        }

        #[template_callback]
        fn on_retry_clicked(&self) {
            self.main_stack.set_visible_child_name("form");
        }
    }

    impl PpsImportCertificateDialog {
        fn populate_database_list(&self) {
            let databases = nss_utils::discover_nss_databases();
            let list_box = &self.database_list;

            // Clear existing rows
            while let Some(row) = list_box.row_at_index(0) {
                list_box.remove(&row);
            }

            // Reset radio group
            self.database_radio_group.replace(None);

            if databases.is_empty() {
                // Show message if no databases found
                let row = adw::ActionRow::builder()
                    .title(gettext("No NSS databases found"))
                    .subtitle(gettext(
                        "Install Firefox or create a system certificate store",
                    ))
                    .sensitive(false)
                    .build();
                list_box.insert(&row, -1);
                return;
            }

            for db in databases {
                let title = if let Some(ref profile) = db.profile_name {
                    format!("{} - {}", db.name, profile)
                } else {
                    db.name.clone()
                };

                let row = adw::ActionRow::builder()
                    .title(&title)
                    .subtitle(db.path.to_string_lossy())
                    .build();

                let check_button = gtk::CheckButton::builder()
                    .valign(gtk::Align::Center)
                    .build();

                row.add_prefix(&check_button);
                row.set_activatable_widget(Some(&check_button));

                // Connect toggled signal
                let db_clone = db.clone();
                check_button.connect_toggled(glib::clone!(
                    #[weak(rename_to = dialog)]
                    self,
                    move |button| {
                        if button.is_active() {
                            dialog.selected_database.replace(Some(db_clone.clone()));
                            dialog.update_import_button_sensitivity();
                        }
                    }
                ));

                // Set up radio group
                let group = self.database_radio_group.borrow();
                if let Some(first) = group.as_ref() {
                    check_button.set_group(Some(first));
                } else {
                    drop(group);
                    self.database_radio_group
                        .replace(Some(check_button.clone()));
                    // Select the first database by default
                    check_button.set_active(true);
                }

                list_box.insert(&row, -1);
            }
        }

        fn handle_file_chosen(&self, result: Result<gio::File, glib::Error>) {
            match result {
                Ok(file) => {
                    if let Some(path) = file.path() {
                        let filename = path
                            .file_name()
                            .map(|n| n.to_string_lossy().to_string())
                            .unwrap_or_else(|| gettext("Unknown file"));

                        self.certificate_file_row.set_title(&filename);
                        self.certificate_file_row
                            .set_subtitle(&path.to_string_lossy());
                        self.selected_file.replace(Some(path));
                        self.update_import_button_sensitivity();
                    }
                }
                Err(e) => {
                    log::debug!("File dialog cancelled or error: {}", e);
                }
            }
        }

        fn update_import_button_sensitivity(&self) {
            let has_file = self.selected_file.borrow().is_some();
            let has_password = !self.password_entry.text().is_empty();
            let has_database = self.selected_database.borrow().is_some();

            self.import_button
                .set_sensitive(has_file && has_password && has_database);
        }

        fn start_import(&self) {
            let Some(cert_path) = self.selected_file.borrow().clone() else {
                return;
            };
            let Some(db_info) = self.selected_database.borrow().clone() else {
                return;
            };

            let password = self.password_entry.text().to_string();
            let db_name = db_info.name.clone();
            let db_path = db_info.path.clone();

            // Show progress
            self.main_stack.set_visible_child_name("progress");
            self.progress_spinner.set_spinning(true);

            // Run import in background
            let widget = self.obj().clone();
            glib::spawn_future_local(async move {
                let result = gio::spawn_blocking(move || {
                    nss_utils::import_certificate(&cert_path, &db_path, &password)
                })
                .await;

                let imp = widget.imp();
                imp.progress_spinner.set_spinning(false);

                match result {
                    Ok(Ok(())) => {
                        imp.import_successful.set(true);
                        imp.success_details_label.set_text(
                            &formatx!(gettext("Certificate imported to {}"), &db_name)
                                .expect("Wrong format in translated string"),
                        );
                        imp.main_stack.set_visible_child_name("success");
                        widget.emit_by_name::<()>("import-completed", &[&true]);
                    }
                    Ok(Err(e)) => {
                        imp.error_details_label.set_text(&e);
                        imp.main_stack.set_visible_child_name("error");
                        widget.emit_by_name::<()>("import-completed", &[&false]);
                    }
                    Err(e) => {
                        imp.error_details_label
                            .set_text(&format!("Internal error: {:?}", e));
                        imp.main_stack.set_visible_child_name("error");
                        widget.emit_by_name::<()>("import-completed", &[&false]);
                    }
                }
            });
        }
    }
}

glib::wrapper! {
    pub struct PpsImportCertificateDialog(ObjectSubclass<imp::PpsImportCertificateDialog>)
        @extends gtk::Widget, adw::Dialog,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget;
}

impl PpsImportCertificateDialog {
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    pub fn import_successful(&self) -> bool {
        self.imp().import_successful.get()
    }

    pub fn toast_overlay(&self) -> &adw::ToastOverlay {
        &self.imp().toast_overlay
    }
}

impl Default for PpsImportCertificateDialog {
    fn default() -> Self {
        Self::new()
    }
}
