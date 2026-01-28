use crate::deps::*;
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

            // Ensure signatures directory exists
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
    // Create a new signature manager
    pub fn new() -> Self {
        glib::Object::builder().build()
    }

    pub fn list_signatures(&self) -> Vec<SignatureMetadata> {
        let imp = self.imp();

        // Load metadata if not cached
        if imp.metadata.borrow().is_none() {
            match imp.load_metadata() {
                Ok(metadata) => {
                    *imp.metadata.borrow_mut() = Some(metadata);
                }
                Err(e) => {
                    log::error!("Failed to load signatures: {}", e);
                    return Vec::new();
                }
            }
        }

        // Return signatures that are not pending deletion
        imp.metadata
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

    /// Add a new signature
    pub fn add_signature(
        &self,
        name: &str,
        image_data: &[u8],
        width: i32,
        height: i32,
    ) -> Result<String, glib::Error> {
        let imp = self.imp();

        // Load metadata
        let mut metadata = imp.load_metadata()?;

        // Generate unique ID
        let id = imp::PpsSignatureManager::generate_id();
        let filename = format!("signature_{}.png", id);

        // Save PNG file
        let signatures_dir = imp::PpsSignatureManager::get_signatures_dir();
        let image_path = signatures_dir.join(&filename);

        std::fs::write(&image_path, image_data).map_err(|e| {
            glib::Error::new(
                glib::FileError::Failed,
                &format!("Failed to save signature image: {}", e),
            )
        })?;

        // Create new signature entry
        let signature = SignatureMetadata {
            id: id.clone(),
            name: name.to_string(),
            filename,
            creation_date: imp::PpsSignatureManager::get_current_timestamp(),
            width,
            height,
            pending_deletion: None,
            deletion_time: None,
        };

        // Add to metadata
        metadata.signatures.push(signature);

        // Save metadata
        imp.save_metadata(&metadata)?;

        // Update cache
        *imp.metadata.borrow_mut() = Some(metadata);

        // Emit signal
        self.emit_by_name::<()>("signatures-list-changed", &[]);

        log::info!("Added signature: {} ({})", name, id);

        Ok(id)
    }

    // Get a specific signature by ID
    pub fn get_signature(&self, id: &str) -> Option<SignatureMetadata> {
        let imp = self.imp();

        if imp.metadata.borrow().is_none() {
            if let Ok(metadata) = imp.load_metadata() {
                *imp.metadata.borrow_mut() = Some(metadata);
            }
        }

        imp.metadata
            .borrow()
            .as_ref()
            .and_then(|m| m.signatures.iter().find(|s| s.id == id).cloned())
    }

    /// Mark a signature for deletion (soft delete)
    pub fn mark_for_deletion(&self, id: &str) -> Result<(), glib::Error> {
        let imp = self.imp();

        // Load current metadata
        let mut metadata = imp.load_metadata()?;

        // Find the signature
        let signature = metadata
            .signatures
            .iter_mut()
            .find(|s| s.id == id)
            .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

        signature.pending_deletion = Some(true);
        signature.deletion_time = Some(imp::PpsSignatureManager::get_current_timestamp());

        // Save metadata
        imp.save_metadata(&metadata)?;

        // Update cache
        *imp.metadata.borrow_mut() = Some(metadata);

        // Emit signal
        self.emit_by_name::<()>("signatures-list-changed", &[]);

        log::info!("Marked signature for deletion: {}", id);

        Ok(())
    }

    // Restore a signature from deletion
    pub fn restore_from_deletion(&self, id: &str) -> Result<(), glib::Error> {
        let imp = self.imp();

        // Load current metadata
        let mut metadata = imp.load_metadata()?;

        // Find the signature
        let signature = metadata
            .signatures
            .iter_mut()
            .find(|s| s.id == id)
            .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

        // Just clear deletion flags - file is still in its original location
        signature.pending_deletion = None;
        signature.deletion_time = None;

        // Save metadata
        imp.save_metadata(&metadata)?;

        // Update cache
        *imp.metadata.borrow_mut() = Some(metadata);

        // Emit signal
        self.emit_by_name::<()>("signatures-list-changed", &[]);

        log::info!("Restored signature from deletion: {}", id);

        Ok(())
    }

    /// Permanently delete a signature
    pub fn permanently_delete(&self, id: &str) -> Result<(), glib::Error> {
        let imp = self.imp();

        // Load current metadata
        let mut metadata = imp.load_metadata()?;

        // Find the signature index
        let index = metadata
            .signatures
            .iter()
            .position(|s| s.id == id)
            .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

        let signature = &metadata.signatures[index];

        let signatures_dir = imp::PpsSignatureManager::get_signatures_dir();
        let image_path = signatures_dir.join(&signature.filename);

        if image_path.exists() {
            std::fs::remove_file(&image_path).map_err(|e| {
                glib::Error::new(
                    glib::FileError::Failed,
                    &format!("Failed to delete signature file: {}", e),
                )
            })?;
        }

        // Remove from metadata
        metadata.signatures.remove(index);

        // Save metadata
        imp.save_metadata(&metadata)?;

        // Update cache
        *imp.metadata.borrow_mut() = Some(metadata);

        // Emit signal
        self.emit_by_name::<()>("signatures-list-changed", &[]);

        log::info!("Permanently deleted signature: {}", id);

        Ok(())
    }

    /// Get the full path to a signature image file
    pub fn get_signature_path(&self, id: &str) -> Option<PathBuf> {
        self.get_signature(id)
            .map(|sig| imp::PpsSignatureManager::get_signatures_dir().join(&sig.filename))
    }

    /// Update an existing signature
    pub fn update_signature(
        &self,
        id: &str,
        name: &str,
        image_data: &[u8],
        width: i32,
        height: i32,
    ) -> Result<(), glib::Error> {
        let imp = self.imp();

        // Step 1: Load metadata (reuse helper)
        let mut metadata = imp.load_metadata()?;

        // Step 2: Find the signature (same pattern as mark_for_deletion)
        let signature = metadata
            .signatures
            .iter_mut()
            .find(|s| s.id == id)
            .ok_or_else(|| glib::Error::new(glib::FileError::Noent, "Signature not found"))?;

        // Step 3: Perform modifications
        // Update metadata fields
        signature.name = name.to_string();
        signature.width = width;
        signature.height = height;

        // Save updated image file (reuse get_signatures_dir helper)
        let signatures_dir = imp::PpsSignatureManager::get_signatures_dir();
        let image_path = signatures_dir.join(&signature.filename);

        std::fs::write(&image_path, image_data).map_err(|e| {
            glib::Error::new(
                glib::FileError::Failed,
                &format!("Failed to save signature image: {}", e),
            )
        })?;

        // Step 4: Persist changes (same pattern as all other methods)
        imp.save_metadata(&metadata)?;
        *imp.metadata.borrow_mut() = Some(metadata);

        // Step 5: Signal and log (same pattern as all other methods)
        self.emit_by_name::<()>("signatures-list-changed", &[]);
        log::info!("Updated signature: {}", id);

        Ok(())
    }
}
