use crate::date_selection_row::PpsDateSelectionRow;
use crate::deps::*;

mod imp {
    use super::*;

    #[derive(Properties, Default, Debug, CompositeTemplate)]
    #[properties(wrapper_type = super::PpsMetadataEditPage)]
    #[template(resource = "/org/gnome/papers/ui/metadata-edit-page.ui")]
    pub struct PpsMetadataEditPage {
        #[property(get, set = Self::set_document)]
        pub(super) document: RefCell<Option<Document>>,
        #[property(get, set)]
        pub(super) modified: RefCell<bool>,
        #[template_child]
        pub(super) title_row: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) author_row: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) creator_row: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) subject_row: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) producer_row: TemplateChild<adw::EntryRow>,
        #[template_child]
        pub(super) creation_row: TemplateChild<PpsDateSelectionRow>,
        #[template_child]
        pub(super) modification_row: TemplateChild<PpsDateSelectionRow>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsMetadataEditPage {
        const NAME: &'static str = "PpsMetadataEditPage";
        type Type = super::PpsMetadataEditPage;
        type ParentType = adw::NavigationPage;

        fn class_init(klass: &mut Self::Class) {
            crate::date_selection_row::PpsDateSelectionRow::ensure_type();
            klass.bind_template();
            klass.bind_template_instance_callbacks();
        }

        fn instance_init(obj: &InitializingObject<Self>) {
            obj.init_template();
        }
    }

    impl PpsMetadataEditPage {
        fn set_document(&self, document: Option<Document>) {
            if let Some(document) = document.as_ref() {
                let info = document.info().unwrap();
                self.set_properties_from_info(&info);
            }
            self.document.replace(document);
        }

        pub(super) fn set_properties_from_info(&self, info: &DocumentInfo) {
            macro_rules! update_entry_row {
                ($row:ident, $prop:ident) => {
                    let text = match info.$prop() {
                        Some(text) => text.to_string(),
                        None => String::new(),
                    };
                    self.$row.set_text(&text);
                    self.$row.connect_changed(glib::clone!(
                        #[weak(rename_to=imp)]
                        self,
                        move |_| {
                            imp.obj().set_modified(true);
                        }
                    ));
                };
            }
            update_entry_row!(title_row, title);
            update_entry_row!(author_row, author);
            update_entry_row!(creator_row, creator);
            update_entry_row!(subject_row, subject);
            update_entry_row!(producer_row, producer);
            self.creation_row.set_date(info.creation_datetime());
            self.modification_row.set_date(info.modified_datetime());
        }
    }

    #[glib::derived_properties]
    impl ObjectImpl for PpsMetadataEditPage {
        fn constructed(&self) {
            self.parent_constructed();
        }
    }

    impl WidgetImpl for PpsMetadataEditPage {}
    impl NavigationPageImpl for PpsMetadataEditPage {}
}

glib::wrapper! {
    pub struct PpsMetadataEditPage(ObjectSubclass<imp::PpsMetadataEditPage>)
        @extends gtk::Widget, adw::NavigationPage,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget;
}

impl Default for PpsMetadataEditPage {
    fn default() -> Self {
        Self::new()
    }
}

fn none_if_empty<'a>(s: &'a str) -> Option<&'a str> {
    if s == "" { None } else { Some(s) }
}

#[gtk::template_callbacks]
impl PpsMetadataEditPage {
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    fn escape(&self) {
        self.set_modified(false);
        self.activate_action("navigation.pop", None).unwrap();
    }

    #[template_callback]
    fn on_cancel_clicked(&self, _source: &gtk::Button) {
        let Some(info) = self.document().and_then(|d| d.info()) else {
            return;
        };
        self.imp().set_properties_from_info(&info);

        self.escape();
    }

    #[template_callback]
    fn on_save_clicked(&self, _source: &gtk::Button) {
        let Some(info) = self.document().and_then(|d| d.info()) else {
            return;
        };
        let _guard = info.freeze_notify();

        info.set_title(none_if_empty(&self.imp().title_row.text()));
        info.set_author(none_if_empty(&self.imp().author_row.text()));
        info.set_producer(none_if_empty(&self.imp().producer_row.text()));
        info.set_creator(none_if_empty(&self.imp().creator_row.text()));
        info.set_subject(none_if_empty(&self.imp().subject_row.text()));

        info.set_created_datetime(self.imp().creation_row.date().as_ref());
        info.set_modified_datetime(self.imp().modification_row.date().as_ref());

        self.escape();
    }
}
