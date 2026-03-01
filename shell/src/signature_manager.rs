use crate::deps::*;
use gdk::gdk_pixbuf;
use serde::{Deserialize, Serialize};
use std::path::PathBuf;
use std::sync::OnceLock;

/// Metadata for a single signature
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SignatureMetadata {
    pub id: String,
    pub name: String,
    pub filename: String,
    pub creation_date: String, // ISO 8601 format
    pub width: i32,
    pub height: i32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pending_deletion: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub deletion_time: Option<String>,
}

// Metadata for a digital signature configuration (certificate + display options)
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DigitalSignatureMetadata {
    pub id: String,
    pub name: String,
    // Id of the visual SignatureMetadata to use, or None for no visible signature
    #[serde(skip_serializing_if = "Option::is_none")]
    pub visual_signature_id: Option<String>,
    pub show_name: bool,
    pub show_distinguished_name: bool,
    pub show_date: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub location: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    pub show_labels: bool,
}

impl DigitalSignatureMetadata {
    pub fn new(id: String, name: String) -> Self {
        Self {
            id,
            name,
            visual_signature_id: None,
            show_name: true,
            show_distinguished_name: false,
            show_date: true,
            location: None,
            reason: None,
            show_labels: true,
        }
    }
}

/// Root metadata structure for the JSON file
#[derive(Debug, Clone, Serialize, Deserialize)]
struct MetadataFile {
    version: u32,
    signatures: Vec<SignatureMetadata>,
}

impl Default for MetadataFile {
    fn default() -> Self {
        Self {
            version: 1,
            signatures: Vec::new(),
        }
    }
}

mod imp {
    use super::*;

    #[derive(Debug, Default)]
    pub struct PpsSignatureManager {
        // Cache of loaded metadata
        pub(super) metadata: RefCell<Option<MetadataFile>>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for PpsSignatureManager {
        const NAME: &'static str = "PpsSignatureManager";
        type Type = super::PpsSignatureManager;
        type ParentType = glib::Object;
    }

    impl ObjectImpl for PpsSignatureManager {
        fn signals() -> &'static [glib::subclass::Signal] {
            static SIGNALS: OnceLock<Vec<glib::subclass::Signal>> = OnceLock::new();
            SIGNALS.get_or_init(|| {
                vec![glib::subclass::Signal::builder("signatures-list-changed").build()]
            })
        }

        fn constructed(&self) {
            self.parent_constructed();

            if let Err(e) = self.ensure_signatures_dir() {
                log::error!("Failed to create signatures directory: {}", e);
            }
        }
    }

    impl PpsSignatureManager {
        fn ensure_signatures_dir(&self) -> Result<(), glib::Error> {
            let dir = Self::get_signatures_dir();

            if !dir.exists() {
                std::fs::create_dir_all(&dir).map_err(|e| {
                    glib::Error::new(
                        glib::FileError::Failed,
                        &format!("Failed to create signatures directory: {}", e),
                    )
                })?;
            }

            Ok(())
        }

        /// Get the signatures directory path
        pub(super) fn get_signatures_dir() -> PathBuf {
            let mut path = glib::user_data_dir();
            path.push("papers");
            path.push("signatures");
            path
        }

        fn get_metadata_path() -> PathBuf {
            Self::get_signatures_dir().join("metadata.json")
        }

        // Compute the path for a signature image purely from its ID
        fn signature_path_for_id(id: &str) -> PathBuf {
            Self::get_signatures_dir().join(format!("signature_{}.png", id))
        }

        // Load metadata from disk or create default if disk doesn't exist
        pub(super) fn load_metadata(&self) -> Result<MetadataFile, glib::Error> {
            let path = Self::get_metadata_path();

            if !path.exists() {
                let metadata = MetadataFile::default();
                self.save_metadata(&metadata)?;
                return Ok(metadata);
            }

            let content = std::fs::read_to_string(&path).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to read metadata.json: {}", e),
                )
            })?;

            serde_json::from_str(&content).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to parse metadata.json: {}", e),
                )
            })
        }

        // Save metadata to disk
        pub(super) fn save_metadata(&self, metadata: &MetadataFile) -> Result<(), glib::Error> {
            let path = Self::get_metadata_path();

            let content = serde_json::to_string_pretty(metadata).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to serialize metadata: {}", e),
                )
            })?;

            std::fs::write(&path, content).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to write metadata.json: {}", e),
                )
            })
        }

        // Generate unique ID for a new signature (timestamp-based)
        pub(super) fn generate_id() -> String {
            use std::time::{SystemTime, UNIX_EPOCH};
            let timestamp = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .expect("System time is before UNIX epoch")
                .as_secs();
            format!("sig_{}", timestamp)
        }

        /// Get current timestamp in ISO 8601 format
        pub(super) fn get_current_timestamp() -> String {
            use chrono::Utc;
            Utc::now().to_rfc3339()
        }

        pub(super) fn list_signatures(&self) -> Vec<SignatureMetadata> {
            if self.metadata.borrow().is_none() {
                match self.load_metadata() {
                    Ok(metadata) => {
                        *self.metadata.borrow_mut() = Some(metadata);
                    }
                    Err(e) => {
                        log::error!("Failed to load signatures: {}", e);
                        return Vec::new();
                    }
                }
            }

            self.metadata
                .borrow()
                .as_ref()
                .map(|m| {
                    m.signatures
                        .iter()
                        .filter(|s| !s.pending_deletion.unwrap_or(false))
                        .cloned()
                        .collect()
                })
                .unwrap_or_default()
        }

        pub(super) fn add_signature(
            &self,
            name: &str,
            pixbuf: &gdk_pixbuf::Pixbuf,
        ) -> Result<String, glib::Error> {
            let mut metadata = self.load_metadata()?;

            let id = Self::generate_id();
            let filename = format!("signature_{}.png", id);
            let image_path = Self::signature_path_for_id(&id);

            let png_data = pixbuf.save_to_bufferv("png", &[]).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to encode signature as PNG: {}", e),
                )
            })?;

            std::fs::write(&image_path, &png_data).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to save signature image: {}", e),
                )
            })?;

            let signature = SignatureMetadata {
                id: id.clone(),
                name: name.to_string(),
                filename,
                creation_date: Self::get_current_timestamp(),
                width: pixbuf.width(),
                height: pixbuf.height(),
                pending_deletion: None,
                deletion_time: None,
            };

            metadata.signatures.push(signature);
            self.save_metadata(&metadata)?;
            *self.metadata.borrow_mut() = Some(metadata);

            self.obj()
                .emit_by_name::<()>("signatures-list-changed", &[]);

            log::info!("Added signature: {} ({})", name, id);

            Ok(id)
        }

        pub(super) fn get_signature(&self, id: &str) -> Option<SignatureMetadata> {
            if self.metadata.borrow().is_none() {
                if let Ok(metadata) = self.load_metadata() {
                    *self.metadata.borrow_mut() = Some(metadata);
                }
            }

            self.metadata
                .borrow()
                .as_ref()
                .and_then(|m| m.signatures.iter().find(|s| s.id == id).cloned())
        }

        pub(super) fn mark_for_deletion(&self, id: &str) -> Result<(), glib::Error> {
            let mut metadata = self.load_metadata()?;

            let signature = metadata
                .signatures
                .iter_mut()
                .find(|s| s.id == id)
                .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

            signature.pending_deletion = Some(true);
            signature.deletion_time = Some(Self::get_current_timestamp());

            self.save_metadata(&metadata)?;
            *self.metadata.borrow_mut() = Some(metadata);

            self.obj()
                .emit_by_name::<()>("signatures-list-changed", &[]);

            log::info!("Marked signature for deletion: {}", id);

            Ok(())
        }

        pub(super) fn restore_from_deletion(&self, id: &str) -> Result<(), glib::Error> {
            // Verify existence before loading mutable metadata
            self.get_signature(id)
                .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

            let mut metadata = self.load_metadata()?;

            let signature = metadata.signatures.iter_mut().find(|s| s.id == id).unwrap(); // safe: get_signature succeeded above

            signature.pending_deletion = None;
            signature.deletion_time = None;

            self.save_metadata(&metadata)?;
            *self.metadata.borrow_mut() = Some(metadata);

            self.obj()
                .emit_by_name::<()>("signatures-list-changed", &[]);

            log::info!("Restored signature from deletion: {}", id);

            Ok(())
        }

        pub(super) fn permanently_delete(&self, id: &str) -> Result<(), glib::Error> {
            let image_path = Self::signature_path_for_id(id);

            let mut metadata = self.load_metadata()?;

            let had_entry = metadata.signatures.iter().any(|s| s.id == id);
            if !had_entry {
                return Err(glib::Error::new(
                    glib::FileError::Noent,
                    "Signature not found",
                ));
            }

            if image_path.exists() {
                std::fs::remove_file(&image_path).map_err(|e| {
                    glib::Error::new(
                        glib::FileError::Failed,
                        &format!("Failed to delete signature file: {}", e),
                    )
                })?;
            }

            metadata.signatures.retain(|s| s.id != id);
            self.save_metadata(&metadata)?;
            *self.metadata.borrow_mut() = Some(metadata);

            self.obj()
                .emit_by_name::<()>("signatures-list-changed", &[]);

            log::info!("Permanently deleted signature: {}", id);

            Ok(())
        }

        pub(super) fn get_signature_path(&self, id: &str) -> Option<PathBuf> {
            self.get_signature(id)
                .map(|_| Self::signature_path_for_id(id))
        }

        fn digital_signatures_path() -> PathBuf {
            Self::get_signatures_dir().join("digital-signatures.json")
        }

        fn load_digital_signatures(&self) -> Vec<DigitalSignatureMetadata> {
            let path = Self::digital_signatures_path();
            let Ok(data) = std::fs::read_to_string(&path) else {
                return vec![];
            };
            serde_json::from_str(&data).unwrap_or_default()
        }

        fn write_digital_signatures(
            &self,
            profiles: &[DigitalSignatureMetadata],
        ) -> Result<(), glib::Error> {
            let path = Self::digital_signatures_path();
            let content = serde_json::to_string_pretty(profiles).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to serialize digital signatures: {}", e),
                )
            })?;
            std::fs::write(&path, content).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to write digital-signatures.json: {}", e),
                )
            })
        }

        pub(super) fn get_digital_signatures(&self) -> Vec<DigitalSignatureMetadata> {
            self.load_digital_signatures()
        }

        pub(super) fn get_digital_signature(&self, id: &str) -> Option<DigitalSignatureMetadata> {
            self.load_digital_signatures()
                .into_iter()
                .find(|p| p.id == id)
        }

        pub(super) fn save_digital_signature(
            &self,
            profile: &DigitalSignatureMetadata,
        ) -> Result<(), glib::Error> {
            let mut profiles = self.load_digital_signatures();
            if let Some(existing) = profiles.iter_mut().find(|p| p.id == profile.id) {
                *existing = profile.clone();
            } else {
                profiles.push(profile.clone());
            }
            self.write_digital_signatures(&profiles)
        }

        pub(super) fn delete_digital_signature(&self, id: &str) -> Result<(), glib::Error> {
            let mut profiles = self.load_digital_signatures();
            profiles.retain(|p| p.id != id);
            self.write_digital_signatures(&profiles)
        }

        pub(super) fn update_signature(
            &self,
            id: &str,
            name: &str,
            pixbuf: &gdk_pixbuf::Pixbuf,
        ) -> Result<(), glib::Error> {
            let image_path = self
                .get_signature_path(id)
                .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

            let mut metadata = self.load_metadata()?;

            let signature = metadata.signatures.iter_mut().find(|s| s.id == id).unwrap();

            signature.name = name.to_string();
            signature.width = pixbuf.width();
            signature.height = pixbuf.height();

            let png_data = pixbuf.save_to_bufferv("png", &[]).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to encode signature as PNG: {}", e),
                )
            })?;

            std::fs::write(&image_path, &png_data).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to save signature image: {}", e),
                )
            })?;

            self.save_metadata(&metadata)?;
            *self.metadata.borrow_mut() = Some(metadata);

            self.obj()
                .emit_by_name::<()>("signatures-list-changed", &[]);
            log::info!("Updated signature: {}", id);

            Ok(())
        }
    }
}

glib::wrapper! {
    pub struct PpsSignatureManager(ObjectSubclass<imp::PpsSignatureManager>);
}

impl Default for PpsSignatureManager {
    fn default() -> Self {
        Self::new()
    }
}

impl PpsSignatureManager {
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    pub fn list_signatures(&self) -> Vec<SignatureMetadata> {
        self.imp().list_signatures()
    }

    pub fn add_signature(
        &self,
        name: &str,
        pixbuf: &gdk_pixbuf::Pixbuf,
    ) -> Result<String, glib::Error> {
        self.imp().add_signature(name, pixbuf)
    }

    pub fn get_signature(&self, id: &str) -> Option<SignatureMetadata> {
        self.imp().get_signature(id)
    }

    pub fn mark_for_deletion(&self, id: &str) -> Result<(), glib::Error> {
        self.imp().mark_for_deletion(id)
    }

    pub fn restore_from_deletion(&self, id: &str) -> Result<(), glib::Error> {
        self.imp().restore_from_deletion(id)
    }

    pub fn permanently_delete(&self, id: &str) -> Result<(), glib::Error> {
        self.imp().permanently_delete(id)
    }

    pub fn get_signature_path(&self, id: &str) -> Option<PathBuf> {
        self.imp().get_signature_path(id)
    }

    pub fn update_signature(
        &self,
        id: &str,
        name: &str,
        pixbuf: &gdk_pixbuf::Pixbuf,
    ) -> Result<(), glib::Error> {
        self.imp().update_signature(id, name, pixbuf)
    }

    // Return all saved digital signature profiles
    pub fn get_digital_signatures(&self) -> Vec<DigitalSignatureMetadata> {
        self.imp().get_digital_signatures()
    }

    // Return a single digital signature profile by id
    pub fn get_digital_signature(&self, id: &str) -> Option<DigitalSignatureMetadata> {
        self.imp().get_digital_signature(id)
    }

    // Insert or update a digital signature profile
    pub fn save_digital_signature(
        &self,
        profile: &DigitalSignatureMetadata,
    ) -> Result<(), glib::Error> {
        self.imp().save_digital_signature(profile)
    }

    // Remove a digital signature profile by id
    pub fn delete_digital_signature(&self, id: &str) -> Result<(), glib::Error> {
        self.imp().delete_digital_signature(id)
    }
}
