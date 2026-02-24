use crate::ffi;
use crate::Signature;

use glib::translate::*;

/* Manual extensions for image_path methods */
impl Signature {
    #[doc(alias = "pps_signature_set_image_path")]
    pub fn set_image_path(&self, image_path: &str) {
        unsafe {
            ffi::pps_signature_set_image_path(self.to_glib_none().0, image_path.to_glib_none().0);
        }
    }

    #[doc(alias = "pps_signature_get_image_path")]
    pub fn image_path(&self) -> Option<glib::GString> {
        unsafe { from_glib_none(ffi::pps_signature_get_image_path(self.to_glib_none().0)) }
    }
}
