use crate::deps::*;
use crate::signature_manager::{DigitalSignatureMetadata, PpsSignatureManager};
use std::cell::Cell;
use std::sync::OnceLock;

const SIGNATURE_PREVIEW_MAX_WIDTH: f64 = 100.0;
const SIGNATURE_PREVIEW_MAX_HEIGHT: f64 = 45.0;

mod imp {
    use super::*;

    #[derive(Debug, CompositeTemplate, glib::Properties)]
    #[template(resource = "/org/gnome/papers/ui/digital-signature-chooser.ui")]
    #[properties(wrapper_type = super::PpsDigitalSignatureChooser)]
    pub struct PpsDigitalSignatureChooser {
        #[template_child]
        pub(super) list_container: TemplateChild<gtk::Box>,
        #[template_child]
        pub(super) profiles_listbox: TemplateChild<gtk::ListBox>,
        #[template_child]
        pub(super) add_profile_row: TemplateChild<adw::ButtonRow>,

        #[property(name = "signature-manager", get, set = Self::set_signature_manager, nullable)]
        pub(super) signature_manager: RefCell<Option<PpsSignatureManager>>,
        #[property(name = "selected-profile", get, set, nullable)]
        pub(super) selected_profile: RefCell<Option<String>>,
        #[property(name = "has-profiles", get, set)]
        pub(super) has_profiles: Cell<bool>,

        pub(super) dummy_radio_button: gtk::CheckButton,
    }

    impl Default for PpsDigitalSignatureChooser {
        fn default() -> Self {
            Self {
                list_container: Default::default(),
                profiles_listbox: Default::default(),
                add_profile_row: Default::default(),
                signature_manager: Default::default(),
                selected_profile: Default::default(),
                has_profiles: Cell::new(false),
                dummy_radio_button: gtk::CheckButton::builder().visible(false).build(),
            }
        }
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsDigitalSignatureChooser {
        const NAME: &'static str = "PpsDigitalSignatureChooser";
        type Type = super::PpsDigitalSignatureChooser;
        type ParentType = gtk::Box;

        fn class_init(klass: &mut Self::Class) {
            klass.bind_template();
            klass.bind_template_callbacks();
            klass.set_css_name("pps-digital-signature-chooser");
        }

        fn instance_init(obj: &InitializingObject<Self>) {
            obj.init_template();
        }
    }

    #[glib::derived_properties]
    impl ObjectImpl for PpsDigitalSignatureChooser {
        fn signals() -> &'static [glib::subclass::Signal] {
            static SIGNALS: OnceLock<Vec<glib::subclass::Signal>> = OnceLock::new();
            SIGNALS.get_or_init(|| {
                vec![
                    glib::subclass::Signal::builder("selection-changed")
                        .param_types([Option::<String>::static_type()])
                        .build(),
                    glib::subclass::Signal::builder("edit-profile")
                        .param_types([String::static_type()])
                        .build(),
                ]
            })
        }

        fn constructed(&self) {
            self.parent_constructed();
        }
    }

    impl WidgetImpl for PpsDigitalSignatureChooser {}
    impl BoxImpl for PpsDigitalSignatureChooser {}

    #[gtk::template_callbacks]
    impl PpsDigitalSignatureChooser {
        #[template_callback]
        fn on_add_profile_clicked(&self) {
            let id = glib::uuid_string_random().to_string();
            self.obj().emit_by_name::<()>("edit-profile", &[&id]);
        }

        fn set_signature_manager(&self, manager: Option<PpsSignatureManager>) {
            self.signature_manager.replace(manager);
            self.obj().refresh_profiles();
        }

        pub(super) fn refresh_profiles(&self) {
            let listbox = &self.profiles_listbox;

            // Remove all rows except add_profile_row
            while let Some(row) = listbox.row_at_index(0) {
                if row == self.add_profile_row.get().upcast::<gtk::ListBoxRow>() {
                    break;
                }
                listbox.remove(&row);
            }

            let manager = self.signature_manager.borrow();
            let profiles = match &*manager {
                Some(m) => m.get_digital_signatures(),
                None => vec![],
            };
            drop(manager);

            self.has_profiles.set(!profiles.is_empty());

            let current = self.selected_profile.borrow().clone();
            let valid = current.filter(|id| profiles.iter().any(|p| &p.id == id));
            self.selected_profile.replace(valid.clone());

            self.insert_no_visible_signature_row(valid.is_none(), 0);

            for (index, profile) in profiles.iter().enumerate() {
                let selected = valid.as_deref() == Some(profile.id.as_str());
                self.add_profile_row_widget(profile, selected, (index + 1) as i32);
            }
        }

        fn insert_no_visible_signature_row(&self, active: bool, index: i32) {
            let row = adw::ActionRow::builder()
                .title(gettext("No Visible Signature"))
                .build();

            let radio = gtk::CheckButton::builder()
                .group(&self.dummy_radio_button)
                .valign(gtk::Align::Center)
                .build();
            if active {
                radio.set_active(true);
            }

            radio.connect_toggled(glib::clone!(
                #[weak(rename_to = obj)]
                self.obj(),
                move |btn| {
                    if btn.is_active() {
                        obj.imp().selected_profile.replace(None);
                        obj.emit_by_name::<()>("selection-changed", &[&Option::<String>::None]);
                    }
                }
            ));

            row.add_prefix(&radio);
            row.set_activatable_widget(Some(&radio));
            self.profiles_listbox.insert(&row, index);
        }

        fn add_profile_row_widget(
            &self,
            profile: &DigitalSignatureMetadata,
            select: bool,
            index: i32,
        ) {
            let mut parts: Vec<String> = vec![];
            if profile.show_name {
                parts.push(gettext("Name"));
            }
            if profile.show_distinguished_name {
                parts.push(gettext("Distinguished Name"));
            }
            if profile.show_date {
                parts.push(gettext("Date"));
            }
            if let Some(ref loc) = profile.location {
                parts.push(loc.clone());
            }
            if let Some(ref reason) = profile.reason {
                parts.push(reason.clone());
            }
            let subtitle = parts.join(" · ");

            let row = adw::ActionRow::builder().build();

            let radio = gtk::CheckButton::builder()
                .group(&self.dummy_radio_button)
                .valign(gtk::Align::Center)
                .build();
            if select {
                radio.set_active(true);
            }

            let profile_id = profile.id.clone();
            radio.connect_toggled(glib::clone!(
                #[weak(rename_to = obj)]
                self.obj(),
                move |btn| {
                    if btn.is_active() {
                        obj.imp().selected_profile.replace(Some(profile_id.clone()));
                        obj.emit_by_name::<()>("selection-changed", &[&Some(profile_id.clone())]);
                    }
                }
            ));

            // Inner card box: houses the signature preview and text metadata together.
            let inner_box = gtk::Box::builder()
                .orientation(gtk::Orientation::Horizontal)
                .spacing(8)
                .margin_top(6)
                .margin_bottom(6)
                .hexpand(true)
                .valign(gtk::Align::Center)
                .build();
            inner_box.add_css_class("card");

            if let Some(ref visual_id) = profile.visual_signature_id {
                let manager = self.signature_manager.borrow();
                if let Some(ref m) = *manager {
                    if let Some(path) = m.get_signature_path(visual_id) {
                        if let Ok(pixbuf) = gdk::gdk_pixbuf::Pixbuf::from_file(&path) {
                            let scale = (SIGNATURE_PREVIEW_MAX_WIDTH / pixbuf.width() as f64)
                                .min(SIGNATURE_PREVIEW_MAX_HEIGHT / pixbuf.height() as f64)
                                .min(1.0);
                            let new_width = (pixbuf.width() as f64 * scale) as i32;
                            let new_height = (pixbuf.height() as f64 * scale) as i32;
                            if let Some(scaled) = pixbuf.scale_simple(
                                new_width,
                                new_height,
                                gdk::gdk_pixbuf::InterpType::Bilinear,
                            ) {
                                let texture = gdk::Texture::for_pixbuf(&scaled);
                                let picture = gtk::Picture::builder()
                                    .paintable(&texture)
                                    .can_shrink(false)
                                    .content_fit(gtk::ContentFit::Contain)
                                    .width_request(new_width)
                                    .height_request(new_height)
                                    .build();
                                picture.add_css_class("signature-preview");
                                inner_box.append(&picture);
                            }
                        }
                    }
                }
            }

            let text_box = gtk::Box::builder()
                .orientation(gtk::Orientation::Vertical)
                .spacing(2)
                .hexpand(true)
                .valign(gtk::Align::Center)
                .margin_top(8)
                .margin_bottom(8)
                .margin_start(8)
                .margin_end(8)
                .build();
            let title_label = gtk::Label::builder()
                .label(&profile.name)
                .xalign(0.0)
                .build();
            text_box.append(&title_label);
            if !subtitle.is_empty() {
                let subtitle_label = gtk::Label::builder().label(&subtitle).xalign(0.0).build();
                subtitle_label.add_css_class("caption");
                subtitle_label.add_css_class("dim-label");
                text_box.append(&subtitle_label);
            }
            inner_box.append(&text_box);

            row.add_prefix(&inner_box);
            row.add_prefix(&radio);
            row.set_activatable_widget(Some(&radio));

            let edit_btn = gtk::Button::builder()
                .icon_name("document-edit-symbolic")
                .valign(gtk::Align::Center)
                .css_classes(vec!["flat", "circular"])
                .tooltip_text(gettext("Edit signing profile"))
                .build();
            let profile_id = profile.id.clone();
            edit_btn.connect_clicked(glib::clone!(
                #[weak(rename_to = obj)]
                self.obj(),
                move |_| {
                    obj.emit_by_name::<()>("edit-profile", &[&profile_id]);
                }
            ));
            row.add_suffix(&edit_btn);
            self.profiles_listbox.insert(&row, index);
        }
    }
}

glib::wrapper! {
    pub struct PpsDigitalSignatureChooser(ObjectSubclass<imp::PpsDigitalSignatureChooser>)
        @extends gtk::Box, gtk::Widget,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget, gtk::Orientable;
}

impl PpsDigitalSignatureChooser {
    pub fn refresh_profiles(&self) {
        self.imp().refresh_profiles();
    }

    pub fn connect_selection_changed<F: Fn(&Self, Option<String>) + 'static>(
        &self,
        f: F,
    ) -> glib::SignalHandlerId {
        self.connect_local("selection-changed", false, move |values| {
            let obj = values[0].get::<Self>().unwrap();
            let id = values[1].get::<Option<String>>().unwrap();
            f(&obj, id);
            None
        })
    }
}
