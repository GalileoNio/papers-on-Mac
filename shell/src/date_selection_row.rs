use crate::deps::*;

mod imp {
    use super::*;

    #[derive(Properties, Default, Debug, CompositeTemplate)]
    #[properties(wrapper_type = super::PpsDateSelectionRow)]
    #[template(resource = "/org/gnome/papers/ui/date-selection-row.ui")]
    pub struct PpsDateSelectionRow {
        #[property(get, set = Self::set_date, nullable)]
        pub(super) date: RefCell<Option<glib::DateTime>>,
        #[template_child]
        pub(super) calendar: TemplateChild<gtk::Calendar>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsDateSelectionRow {
        const NAME: &'static str = "PpsDateSelectionRow";
        type Type = super::PpsDateSelectionRow;
        type ParentType = adw::ActionRow;

        fn class_init(klass: &mut Self::Class) {
            klass.bind_template();

            klass.install_action("date-row.today", None, move |row, _, _| row.today());
            klass.install_action("date-row.tomorrow", None, move |row, _, _| row.tomorrow());
            klass.install_action("date-row.clear", None, move |row, _, _| {
                row.set_date(None::<glib::DateTime>)
            });
        }

        fn instance_init(obj: &glib::subclass::InitializingObject<Self>) {
            obj.init_template();
        }
    }

    impl PpsDateSelectionRow {
        fn set_date(&self, date: Option<glib::DateTime>) {
            match date.as_ref() {
                Some(date) => {
                    // Avoid infinite recursion when updating the Calendar's date
                    if let Some(current_date) = self.date.borrow().as_ref() {
                        if current_date == date {
                            return;
                        }
                    }
                    self.obj().set_subtitle(&date.format("%x").unwrap());
                    self.calendar.select_day(date);
                }
                None => self.obj().set_subtitle(&gettext("No date set")),
            }
            self.date.replace(date);
        }
    }

    #[glib::derived_properties]
    impl ObjectImpl for PpsDateSelectionRow {
        fn constructed(&self) {
            self.parent_constructed();
            self.calendar.connect_day_selected(glib::clone!(
                #[weak(rename_to = imp)]
                self,
                move |_| {
                    imp.obj().set_date(Some(imp.calendar.date()));
                }
            ));
        }
    }

    impl BinImpl for PpsDateSelectionRow {}

    impl ListBoxRowImpl for PpsDateSelectionRow {}

    impl PreferencesRowImpl for PpsDateSelectionRow {}

    impl ActionRowImpl for PpsDateSelectionRow {}

    impl WidgetImpl for PpsDateSelectionRow {}
}

glib::wrapper! {
    pub struct PpsDateSelectionRow(ObjectSubclass<imp::PpsDateSelectionRow>)
        @extends adw::Bin, adw::ActionRow, adw::PreferencesRow, gtk::Widget, gtk::ListBoxRow,
        @implements gtk::Accessible, gtk::Buildable, gtk::ConstraintTarget, gtk::Actionable;
}

impl Default for PpsDateSelectionRow {
    fn default() -> Self {
        Self::new()
    }
}

impl PpsDateSelectionRow {
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    pub(super) fn today(&self) {
        let today_time = glib::DateTime::now_local().unwrap();
        self.set_date(Some(today_time));
    }

    pub(super) fn tomorrow(&self) {
        let tomorrow_time = glib::DateTime::now_local().unwrap().add_days(1).unwrap();
        self.set_date(Some(tomorrow_time));
    }
}
