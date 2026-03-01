use gtk::glib;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct NssDatabaseInfo {
    pub path: PathBuf,
    pub name: String,
    pub profile_name: Option<String>,
}

impl NssDatabaseInfo {
    pub fn new(path: PathBuf, name: String, profile_name: Option<String>) -> Self {
        Self {
            path,
            name,
            profile_name,
        }
    }
}

// Discover all NSS database locations on the system
pub fn discover_nss_databases() -> Vec<NssDatabaseInfo> {
    let mut databases = Vec::new();

    let home_dir = match std::env::var("HOME") {
        Ok(dir) => PathBuf::from(dir),
        Err(_) => return databases,
    };

    // Check Firefox profiles
    discover_firefox_profiles(&home_dir, &mut databases);

    // Check Thunderbird profiles
    discover_thunderbird_profiles(&home_dir, &mut databases);

    // Check system NSS database
    discover_system_nss(&home_dir, &mut databases);

    // Check Chromium/Chrome
    discover_chromium_profiles(&home_dir, &mut databases);

    // Check for Papers' own database (future)
    discover_papers_database(&home_dir, &mut databases);

    databases
}

/// Helper function to discover profiles in a Mozilla-style directory
fn discover_profiles(profile_dir: &Path, app_name: &str, databases: &mut Vec<NssDatabaseInfo>) {
    if let Ok(entries) = fs::read_dir(profile_dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if path.is_dir() && is_nss_database(&path) {
                if let Some(profile_name) = path.file_name().and_then(|n| n.to_str()) {
                    // Skip Crash Reports and hidden directories
                    if !profile_name.contains("Crash") && !profile_name.starts_with('.') {
                        databases.push(NssDatabaseInfo::new(
                            path.clone(),
                            app_name.to_string(),
                            Some(profile_name.to_string()),
                        ));
                    }
                }
            }
        }
    }
}

fn discover_firefox_profiles(home_dir: &Path, databases: &mut Vec<NssDatabaseInfo>) {
    discover_profiles(&home_dir.join(".mozilla/firefox"), "Firefox", databases);
    discover_profiles(
        &home_dir.join("snap/firefox/common/.mozilla/firefox"),
        "Firefox (Snap)",
        databases,
    );
    discover_profiles(
        &home_dir.join(".var/app/org.mozilla.firefox/.mozilla/firefox"),
        "Firefox (Flatpak)",
        databases,
    );
}

fn discover_thunderbird_profiles(home_dir: &Path, databases: &mut Vec<NssDatabaseInfo>) {
    discover_profiles(&home_dir.join(".thunderbird"), "Thunderbird", databases);
    discover_profiles(
        &home_dir.join("snap/thunderbird/common/.thunderbird"),
        "Thunderbird (Snap)",
        databases,
    );
    discover_profiles(
        &home_dir.join(".var/app/org.mozilla.Thunderbird/.thunderbird"),
        "Thunderbird (Flatpak)",
        databases,
    );
}

fn discover_system_nss(home_dir: &Path, databases: &mut Vec<NssDatabaseInfo>) {
    // Legacy ~/.pki/nssdb location
    let pki_dir = home_dir.join(".pki/nssdb");
    if is_nss_database(&pki_dir) {
        databases.push(NssDatabaseInfo::new(
            pki_dir,
            "System NSS Database".to_string(),
            None,
        ));
    }

    // XDG data directories: $XDG_DATA_HOME and $XDG_DATA_DIRS
    for dir in std::iter::once(glib::user_data_dir()).chain(glib::system_data_dirs()) {
        let xdg_pki_dir = dir.join("pki/nssdb");
        if is_nss_database(&xdg_pki_dir) {
            databases.push(NssDatabaseInfo::new(
                xdg_pki_dir,
                "System NSS Database".to_string(),
                None,
            ));
        }
    }
}

fn discover_chromium_profiles(home_dir: &Path, databases: &mut Vec<NssDatabaseInfo>) {
    let snap_chrome = home_dir.join("snap/chromium/common/.pki/nssdb");
    if is_nss_database(&snap_chrome) {
        databases.push(NssDatabaseInfo::new(
            snap_chrome,
            "Chromium (Snap)".to_string(),
            None,
        ));
    }
}

fn discover_papers_database(home_dir: &Path, databases: &mut Vec<NssDatabaseInfo>) {
    // Future: Papers' own NSS database
    let papers_nss = home_dir.join(".local/share/papers/pki/nssdb");
    if is_nss_database(&papers_nss) {
        databases.push(NssDatabaseInfo::new(papers_nss, "Papers".to_string(), None));
    }

    // Also check flatpak location
    let papers_flatpak = home_dir.join(".var/app/org.gnome.Papers/data/papers/pki/nssdb");
    if is_nss_database(&papers_flatpak) {
        databases.push(NssDatabaseInfo::new(
            papers_flatpak,
            "Papers (Flatpak)".to_string(),
            None,
        ));
    }
}

// Check if a directory contains NSS database files
fn is_nss_database(path: &Path) -> bool {
    let has_sql_db = path.join("cert9.db").exists() || path.join("key4.db").exists();
    let has_legacy_db = path.join("cert8.db").exists()
        || path.join("key3.db").exists()
        || path.join("secmod.db").exists();

    has_sql_db || has_legacy_db
}

// Get the path to Papers' own NSS database
#[allow(dead_code)]
pub fn get_papers_nss_database() -> PathBuf {
    let data_dir = glib::user_data_dir();
    data_dir.join("papers").join("pki").join("nssdb")
}

// Initialize a new NSS database at the given path
#[allow(dead_code)]
pub fn initialize_nss_database(db_path: &Path) -> Result<(), String> {
    papers_document::initialize_database(db_path)
}

// Import a PKCS#12 certificate file into an NSS database
pub fn import_certificate(cert_path: &Path, db_path: &Path, password: &str) -> Result<(), String> {
    papers_document::import_certificate(cert_path, db_path, password)
}

// Delete a certificate from an NSS database by nickname
#[allow(dead_code)]
pub fn delete_certificate(db_path: &Path, nickname: &str) -> Result<(), String> {
    papers_document::delete_certificate(db_path, nickname)
}
