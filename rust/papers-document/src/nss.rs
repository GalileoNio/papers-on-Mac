use std::ffi::{c_char, c_int, c_uchar, c_uint, c_ulong, c_void, CStr, CString};
use std::path::Path;
use std::ptr;

// NSS constants
const SEC_SUCCESS: c_int = 0;
type PRBool = c_int;
const PR_TRUE: PRBool = 1;
const PR_FALSE: PRBool = 0;

// CERTCertificate field offsets (x86_64 Linux, verified against NSS headers)
const CERT_SUBJECT_NAME_OFFSET: usize = 8;
const CERT_NICKNAME_OFFSET: usize = 648;

// Opaque NSS types (only used behind pointers)
enum PK11SlotInfo {}
enum CERTCertificate {}
enum SECPKCS12DecoderContext {}

// Linked list types for iterating private keys
#[repr(C)]
struct PRCList {
    next: *mut PRCList,
    prev: *mut PRCList,
}

#[repr(C)]
struct SECKEYPrivateKeyListNode {
    links: PRCList,
    key: *mut c_void, // SECKEYPrivateKey*
}

#[repr(C)]
struct SECKEYPrivateKeyList {
    list: PRCList,      // sentinel node
    arena: *mut c_void, // PLArenaPool*
}

/// Information about a signing-capable certificate from an NSS database.
pub struct SigningCertificateInfo {
    pub nickname: String,
    pub subject_common_name: String,
    pub subject_dn: String,
}

#[repr(C)]
struct SECItem {
    type_: c_uint, // SECItemType, 0 = siBuffer
    data: *mut c_uchar,
    len: c_uint,
}

// Callback types for PKCS#12 decoder (all passed as None)
type DigestOpenFn = Option<unsafe extern "C" fn(*mut c_void, PRBool) -> c_int>;
type DigestCloseFn = Option<unsafe extern "C" fn(*mut c_void, PRBool) -> c_int>;
type DigestIOFn = Option<unsafe extern "C" fn(*mut c_void, *mut c_uchar, c_ulong) -> c_int>;
type NicknameCollisionCb =
    Option<unsafe extern "C" fn(*mut SECItem, *mut PRBool, *mut c_void) -> *mut SECItem>;

unsafe extern "C" {
    // Database slot management
    fn SECMOD_OpenUserDB(moduleSpec: *const c_char) -> *mut PK11SlotInfo;
    fn SECMOD_CloseUserDB(slot: *mut PK11SlotInfo) -> c_int;
    fn PK11_FreeSlot(slot: *mut PK11SlotInfo);
    fn PK11_InitPin(slot: *mut PK11SlotInfo, ssopw: *const c_char, userpw: *const c_char) -> c_int;

    // Certificate lookup and deletion
    fn PK11_FindCertFromNickname(
        nickname: *const c_char,
        wincx: *mut c_void,
    ) -> *mut CERTCertificate;
    fn PK11_DeleteTokenCertAndKey(cert: *mut CERTCertificate, wincx: *mut c_void) -> c_int;
    fn CERT_DestroyCertificate(cert: *mut CERTCertificate);

    // PKCS#12 import pipeline
    fn SEC_PKCS12DecoderStart(
        pwitem: *mut SECItem,
        slot: *mut PK11SlotInfo,
        wincx: *mut c_void,
        dOpen: DigestOpenFn,
        dClose: DigestCloseFn,
        dRead: DigestIOFn,
        dWrite: DigestIOFn,
        dArg: *mut c_void,
    ) -> *mut SECPKCS12DecoderContext;
    fn SEC_PKCS12DecoderUpdate(
        p12dcx: *mut SECPKCS12DecoderContext,
        data: *mut c_uchar,
        len: c_ulong,
    ) -> c_int;
    fn SEC_PKCS12DecoderVerify(p12dcx: *mut SECPKCS12DecoderContext) -> c_int;
    fn SEC_PKCS12DecoderValidateBags(
        p12dcx: *mut SECPKCS12DecoderContext,
        nicknameCb: NicknameCollisionCb,
    ) -> c_int;
    fn SEC_PKCS12DecoderImportBags(p12dcx: *mut SECPKCS12DecoderContext) -> c_int;
    fn SEC_PKCS12DecoderFinish(p12dcx: *mut SECPKCS12DecoderContext);

    // Certificate enumeration (mirrors Poppler's getAvailableSigningCertificates)
    fn PK11_NeedLogin(slot: *mut PK11SlotInfo) -> PRBool;
    fn PK11_Authenticate(slot: *mut PK11SlotInfo, loadCerts: PRBool, wincx: *mut c_void) -> c_int;
    fn PK11_ListPrivateKeysInSlot(slot: *mut PK11SlotInfo) -> *mut SECKEYPrivateKeyList;
    fn PK11_GetCertFromPrivateKey(privKey: *mut c_void) -> *mut CERTCertificate;
    fn SECKEY_DestroyPrivateKeyList(keys: *mut SECKEYPrivateKeyList);

    // Error reporting
    fn PORT_GetError() -> c_int;
    fn PR_ErrorToName(error: c_int) -> *const c_char;
}

// Get a human-readable NSS error message.
fn get_nss_error() -> String {
    unsafe {
        let error_code = PORT_GetError();
        let name_ptr = PR_ErrorToName(error_code);
        if name_ptr.is_null() {
            format!("NSS error code {}", error_code)
        } else {
            CStr::from_ptr(name_ptr).to_string_lossy().into_owned()
        }
    }
}

// Determine the database format prefix from existing files.
fn db_prefix(db_path: &Path) -> &str {
    if db_path.join("cert9.db").exists() {
        "sql"
    } else if db_path.join("cert8.db").exists() {
        "dbm"
    } else {
        "sql"
    }
}

// Build the moduleSpec string for SECMOD_OpenUserDB.
fn build_module_spec(db_path: &Path, force_open: bool) -> CString {
    let prefix = db_prefix(db_path);
    let flags = if force_open { " flags=forceOpen" } else { "" };
    let spec = format!(
        "configdir='{}:{}' tokenDescription='Papers'{}",
        prefix,
        db_path.display(),
        flags
    );
    CString::new(spec).expect("module spec should not contain null bytes")
}

// Convert a UTF-8 password to UCS-2BE with null terminator (PKCS#12 format).
fn password_to_ucs2be(password: &str) -> Vec<u8> {
    let mut result = Vec::new();
    for code_unit in password.encode_utf16() {
        result.push((code_unit >> 8) as u8);
        result.push((code_unit & 0xff) as u8);
    }
    // Null terminator (2 bytes)
    result.push(0);
    result.push(0);
    result
}

// Map common PKCS#12 NSS error names to user-friendly messages.
fn map_pkcs12_error(nss_error: &str) -> String {
    if nss_error.contains("SEC_ERROR_BAD_PASSWORD") {
        "Incorrect password for the certificate file".to_string()
    } else if nss_error.contains("SEC_ERROR_PKCS12_DECODING_PFX") {
        "Invalid or corrupted certificate file".to_string()
    } else {
        format!("Import failed: {}", nss_error)
    }
}

/// Initialize a new NSS database at the given path with an empty password.
pub fn initialize_database(db_path: &Path) -> Result<(), String> {
    std::fs::create_dir_all(db_path).map_err(|e| format!("Failed to create directory: {}", e))?;

    unsafe {
        let spec = build_module_spec(db_path, true);
        let slot = SECMOD_OpenUserDB(spec.as_ptr());
        if slot.is_null() {
            return Err(format!(
                "Failed to create NSS database: {}",
                get_nss_error()
            ));
        }

        let empty_pw = CString::new("").unwrap();
        let rv = PK11_InitPin(slot, ptr::null(), empty_pw.as_ptr());

        SECMOD_CloseUserDB(slot);
        PK11_FreeSlot(slot);

        if rv != SEC_SUCCESS {
            return Err(format!(
                "Failed to set database password: {}",
                get_nss_error()
            ));
        }
    }

    Ok(())
}

/// Import a PKCS#12 certificate file into an NSS database.
pub fn import_certificate(cert_path: &Path, db_path: &Path, password: &str) -> Result<(), String> {
    let p12_data =
        std::fs::read(cert_path).map_err(|e| format!("Failed to read certificate file: {}", e))?;

    let mut pw_bytes = password_to_ucs2be(password);
    let mut pw_item = SECItem {
        type_: 0, // siBuffer
        data: pw_bytes.as_mut_ptr(),
        len: pw_bytes.len() as c_uint,
    };

    unsafe {
        let spec = build_module_spec(db_path, false);
        let slot = SECMOD_OpenUserDB(spec.as_ptr());
        if slot.is_null() {
            return Err(format!("Failed to open NSS database: {}", get_nss_error()));
        }

        let decoder = SEC_PKCS12DecoderStart(
            &mut pw_item,
            slot,
            ptr::null_mut(),
            None,
            None,
            None,
            None,
            ptr::null_mut(),
        );
        if decoder.is_null() {
            SECMOD_CloseUserDB(slot);
            PK11_FreeSlot(slot);
            return Err(format!(
                "Failed to start PKCS#12 decoder: {}",
                get_nss_error()
            ));
        }

        // Feed file data to decoder
        let mut data = p12_data;
        let rv = SEC_PKCS12DecoderUpdate(decoder, data.as_mut_ptr(), data.len() as c_ulong);
        if rv != SEC_SUCCESS {
            let err = map_pkcs12_error(&get_nss_error());
            SEC_PKCS12DecoderFinish(decoder);
            SECMOD_CloseUserDB(slot);
            PK11_FreeSlot(slot);
            return Err(err);
        }

        // Verify integrity
        let rv = SEC_PKCS12DecoderVerify(decoder);
        if rv != SEC_SUCCESS {
            let err = map_pkcs12_error(&get_nss_error());
            SEC_PKCS12DecoderFinish(decoder);
            SECMOD_CloseUserDB(slot);
            PK11_FreeSlot(slot);
            return Err(err);
        }

        // Validate and import bags
        let rv = SEC_PKCS12DecoderValidateBags(decoder, None);
        if rv != SEC_SUCCESS {
            let err = get_nss_error();
            SEC_PKCS12DecoderFinish(decoder);
            SECMOD_CloseUserDB(slot);
            PK11_FreeSlot(slot);
            return Err(format!("Failed to validate certificate: {}", err));
        }

        let rv = SEC_PKCS12DecoderImportBags(decoder);
        let import_err = if rv != SEC_SUCCESS {
            Some(get_nss_error())
        } else {
            None
        };

        SEC_PKCS12DecoderFinish(decoder);
        SECMOD_CloseUserDB(slot);
        PK11_FreeSlot(slot);

        if let Some(err) = import_err {
            return Err(format!("Failed to import certificate: {}", err));
        }
    }

    Ok(())
}

// Read a char* field from a CERTCertificate at the given byte offset.
unsafe fn read_cert_string_field(cert: *const CERTCertificate, offset: usize) -> Option<String> {
    unsafe {
        let field_ptr = *((cert as *const u8).add(offset) as *const *const c_char);
        if field_ptr.is_null() {
            None
        } else {
            Some(CStr::from_ptr(field_ptr).to_string_lossy().into_owned())
        }
    }
}

// Extract the Common Name (CN) from a distinguished name string like
// "CN=John Doe,O=Acme,C=US".
fn extract_common_name(subject_dn: &str) -> String {
    for component in subject_dn.split(',') {
        let trimmed = component.trim();
        if let Some(cn) = trimmed.strip_prefix("CN=") {
            return cn.to_string();
        }
    }
    subject_dn.to_string()
}

/// Get signing-capable certificates from an NSS database.
///
/// Opens the database, iterates private keys to find certificates that can
/// sign, and returns their info. This is the Rust equivalent of Poppler's
/// `NSSCryptoSignBackend::getAvailableSigningCertificates`, scoped to a
/// single database.
pub fn get_signing_certificates(db_path: &Path) -> Vec<SigningCertificateInfo> {
    let mut certs = Vec::new();

    unsafe {
        let spec = build_module_spec(db_path, false);
        let slot = SECMOD_OpenUserDB(spec.as_ptr());
        if slot.is_null() {
            return certs;
        }

        // Authenticate if the slot requires login (e.g. password-protected DB)
        if PK11_NeedLogin(slot) != PR_FALSE {
            let rv = PK11_Authenticate(slot, PR_TRUE, ptr::null_mut());
            if rv != SEC_SUCCESS {
                SECMOD_CloseUserDB(slot);
                PK11_FreeSlot(slot);
                return certs;
            }
        }

        // List private keys — only certs with a private key can sign
        let priv_key_list = PK11_ListPrivateKeysInSlot(slot);
        if !priv_key_list.is_null() {
            let sentinel = &(*priv_key_list).list as *const PRCList as *mut PRCList;
            let mut current = (*priv_key_list).list.next;

            while current != sentinel {
                let node = current as *const SECKEYPrivateKeyListNode;
                let key = (*node).key;

                if !key.is_null() {
                    let cert = PK11_GetCertFromPrivateKey(key);
                    if !cert.is_null() {
                        let nickname =
                            read_cert_string_field(cert, CERT_NICKNAME_OFFSET).unwrap_or_default();
                        let subject = read_cert_string_field(cert, CERT_SUBJECT_NAME_OFFSET)
                            .unwrap_or_default();

                        if !nickname.is_empty() {
                            certs.push(SigningCertificateInfo {
                                nickname,
                                subject_common_name: extract_common_name(&subject),
                                subject_dn: subject,
                            });
                        }

                        CERT_DestroyCertificate(cert);
                    }
                }

                current = (*node).links.next;
            }

            SECKEY_DestroyPrivateKeyList(priv_key_list);
        }

        SECMOD_CloseUserDB(slot);
        PK11_FreeSlot(slot);
    }

    certs
}

/// Open an NSS database so its certificates are accessible for signing.
///
/// The database stays loaded in the NSS module list so that Poppler can
/// find the certificate by nickname when `poppler_document_sign` is called.
pub fn open_database_for_signing(db_path: &Path) -> bool {
    unsafe {
        let spec = build_module_spec(db_path, false);
        let slot = SECMOD_OpenUserDB(spec.as_ptr());
        if slot.is_null() {
            return false;
        }

        if PK11_NeedLogin(slot) != PR_FALSE {
            PK11_Authenticate(slot, PR_TRUE, ptr::null_mut());
        }

        // Intentionally keep the slot open so the certificates remain
        // accessible to Poppler during signing.
        true
    }
}

// Extract the Organization (O) from a distinguished name string.
fn extract_organization(subject_dn: &str) -> String {
    for component in subject_dn.split(',') {
        let trimmed = component.trim();
        if let Some(org) = trimmed.strip_prefix("O=") {
            return org.to_string();
        }
    }
    String::new()
}

/// Extract the organization from a certificate's subject DN.
pub fn organization_from_dn(subject_dn: &str) -> String {
    extract_organization(subject_dn)
}

/// Delete a certificate from an NSS database by nickname.
pub fn delete_certificate(db_path: &Path, nickname: &str) -> Result<(), String> {
    unsafe {
        let spec = build_module_spec(db_path, false);
        let slot = SECMOD_OpenUserDB(spec.as_ptr());
        if slot.is_null() {
            return Err(format!("Failed to open NSS database: {}", get_nss_error()));
        }

        let c_nickname =
            CString::new(nickname).map_err(|_| "Invalid certificate nickname".to_string())?;
        let cert = PK11_FindCertFromNickname(c_nickname.as_ptr(), ptr::null_mut());

        if cert.is_null() {
            SECMOD_CloseUserDB(slot);
            PK11_FreeSlot(slot);
            return Err(format!("Certificate '{}' not found", nickname));
        }

        let rv = PK11_DeleteTokenCertAndKey(cert, ptr::null_mut());
        CERT_DestroyCertificate(cert);
        SECMOD_CloseUserDB(slot);
        PK11_FreeSlot(slot);

        if rv != SEC_SUCCESS {
            return Err(format!("Failed to delete certificate: {}", get_nss_error()));
        }
    }

    Ok(())
}
