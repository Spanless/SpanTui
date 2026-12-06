"""Native Windows CryptoAPI / WinTrust helpers (ctypes, zero PowerShell, zero third-party deps)."""

from __future__ import annotations

import ctypes
import hashlib
import os
import sys
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import List, Optional, Sequence

from devtool.context import DevError, run_cmd

SHELL_CERT_SUBJECT = "CN=Span"
SHELL_CERT_FRIENDLY_NAME = "SpanTui Shell Identity Signing"
CODE_SIGNING_OID = "1.3.6.1.5.5.7.3.3"

_X509_ASN_ENCODING = 0x00000001
_PKCS_7_ASN_ENCODING = 0x00010000
_ENCODING = _X509_ASN_ENCODING | _PKCS_7_ASN_ENCODING

_CERT_STORE_PROV_MEMORY = ctypes.c_void_p(2)
_CERT_STORE_PROV_SYSTEM_W = ctypes.c_void_p(10)
_CERT_STORE_READONLY_FLAG = 0x00008000
_CERT_SYSTEM_STORE_CURRENT_USER = 0x00010000
_CERT_STORE_ADD_ALWAYS = 4

_CERT_X500_NAME_STR = 3
_CERT_NAME_STR_REVERSE_FLAG = 0x02000000
_CERT_NAME_STR_FLAGS = _CERT_X500_NAME_STR | _CERT_NAME_STR_REVERSE_FLAG
_CERT_KEY_PROV_INFO_PROP_ID = 2
_CERT_KEY_CONTEXT_PROP_ID = 5
_CERT_FRIENDLY_NAME_PROP_ID = 11
_CERT_NCRYPT_KEY_HANDLE_PROP_ID = 78

_CERT_FIND_SHA1_HASH = 0x00010000
_CERT_FIND_SUBJECT_CERT = 0x000B0000

_EXPORT_PRIVATE_KEYS = 0x00000004
_REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY = 0x00000002

_CERT_QUERY_OBJECT_FILE = 1
_CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED = 1 << 10
_CERT_QUERY_FORMAT_FLAG_BINARY = 1 << 1
_CMSG_SIGNER_INFO_PARAM = 6

_WTD_UI_NONE = 2
_WTD_REVOKE_NONE = 0
_WTD_CHOICE_FILE = 1
_WTD_STATEACTION_VERIFY = 1
_WTD_STATEACTION_CLOSE = 2
_INVALID_HANDLE_VALUE = ctypes.c_void_p(-1)

_FILETIME_EPOCH_TICKS = 116444736000000000


@dataclass(frozen=True)
class WindowsCertificate:
    subject: str
    issuer: str
    thumbprint: str
    friendly_name: str
    has_private_key: bool
    not_after_utc: datetime
    code_signing: bool
    der_bytes: bytes

    @property
    def is_self_signed(self) -> bool:
        return self.subject == self.issuer


def select_shell_signing_cert(
    certs: Sequence[WindowsCertificate],
    *,
    thumbprint: str = "",
    now_utc: Optional[datetime] = None,
    min_valid_days: int = 30,
) -> WindowsCertificate:
    """Select the unique usable CN=Span code-signing certificate or raise a diagnostic DevError."""
    now = now_utc if now_utc is not None else datetime.now(timezone.utc)
    cutoff = now + timedelta(days=min_valid_days)
    want_thumb = thumbprint.replace(" ", "").upper()

    matches: List[WindowsCertificate] = []
    span_notes: List[str] = []
    for cert in certs:
        reasons: List[str] = []
        if cert.subject != SHELL_CERT_SUBJECT:
            continue
        if not cert.code_signing:
            reasons.append("missing code-signing EKU")
        if not cert.has_private_key:
            reasons.append("no private key")
        if cert.not_after_utc <= cutoff:
            reasons.append(f"expires {cert.not_after_utc.strftime('%Y-%m-%d')}")
        if want_thumb:
            if cert.thumbprint != want_thumb:
                reasons.append(f"thumbprint != {want_thumb}")
        elif cert.friendly_name != SHELL_CERT_FRIENDLY_NAME:
            reasons.append(f"friendlyName={cert.friendly_name!r}")

        if reasons:
            span_notes.append(f"{cert.thumbprint}: {', '.join(reasons)}")
        else:
            matches.append(cert)

    if len(matches) == 1:
        return matches[0]

    selector = f"thumbprint {want_thumb}" if want_thumb else f"friendly name {SHELL_CERT_FRIENDLY_NAME!r}"
    detail = f"Matched {len(matches)} certificate(s) in CurrentUser\\My for {selector}."
    if span_notes:
        detail += " Rejected CN=Span candidate(s): " + "; ".join(span_notes) + "."
    raise DevError(
        "Exactly one usable CN=Span code-signing certificate is required for the shell identity package. "
        "Run `python dev.py vendor cert --backup-dir <folder>` once, or set SPANTUI_MSIX_CERT_THUMBPRINT.\n"
        + detail
    )


class _CRYPTOAPI_BLOB(ctypes.Structure):
    _fields_ = [
        ("cbData", ctypes.c_uint32),
        ("pbData", ctypes.c_void_p),
    ]


class _CRYPT_ALGORITHM_IDENTIFIER(ctypes.Structure):
    _fields_ = [
        ("pszObjId", ctypes.c_char_p),
        ("Parameters", _CRYPTOAPI_BLOB),
    ]


class _FILETIME(ctypes.Structure):
    _fields_ = [
        ("dwLowDateTime", ctypes.c_uint32),
        ("dwHighDateTime", ctypes.c_uint32),
    ]


class _CERT_INFO(ctypes.Structure):
    _fields_ = [
        ("dwVersion", ctypes.c_uint32),
        ("SerialNumber", _CRYPTOAPI_BLOB),
        ("SignatureAlgorithm", _CRYPT_ALGORITHM_IDENTIFIER),
        ("Issuer", _CRYPTOAPI_BLOB),
        ("NotBefore", _FILETIME),
        ("NotAfter", _FILETIME),
        ("Subject", _CRYPTOAPI_BLOB),
    ]


class _CERT_CONTEXT(ctypes.Structure):
    _fields_ = [
        ("dwCertEncodingType", ctypes.c_uint32),
        ("pbCertEncoded", ctypes.POINTER(ctypes.c_ubyte)),
        ("cbCertEncoded", ctypes.c_uint32),
        ("pCertInfo", ctypes.POINTER(_CERT_INFO)),
        ("hCertStore", ctypes.c_void_p),
    ]


class _CTL_USAGE(ctypes.Structure):
    _fields_ = [
        ("cUsageIdentifier", ctypes.c_uint32),
        ("rgpszUsageIdentifier", ctypes.POINTER(ctypes.c_char_p)),
    ]


class _CMSG_SIGNER_INFO(ctypes.Structure):
    _fields_ = [
        ("dwVersion", ctypes.c_uint32),
        ("Issuer", _CRYPTOAPI_BLOB),
        ("SerialNumber", _CRYPTOAPI_BLOB),
    ]


class _GUID(ctypes.Structure):
    _fields_ = [
        ("Data1", ctypes.c_uint32),
        ("Data2", ctypes.c_uint16),
        ("Data3", ctypes.c_uint16),
        ("Data4", ctypes.c_ubyte * 8),
    ]


class _WINTRUST_FILE_INFO(ctypes.Structure):
    _fields_ = [
        ("cbStruct", ctypes.c_uint32),
        ("pcwszFilePath", ctypes.c_wchar_p),
        ("hFile", ctypes.c_void_p),
        ("pgKnownSubject", ctypes.c_void_p),
    ]


class _WINTRUST_DATA(ctypes.Structure):
    _fields_ = [
        ("cbStruct", ctypes.c_uint32),
        ("pPolicyCallbackData", ctypes.c_void_p),
        ("pSIPClientData", ctypes.c_void_p),
        ("dwUIChoice", ctypes.c_uint32),
        ("fdwRevocationChecks", ctypes.c_uint32),
        ("dwUnionChoice", ctypes.c_uint32),
        ("pFile", ctypes.POINTER(_WINTRUST_FILE_INFO)),
        ("dwStateAction", ctypes.c_uint32),
        ("hWVTStateData", ctypes.c_void_p),
        ("pwszURLReference", ctypes.c_wchar_p),
        ("dwProvFlags", ctypes.c_uint32),
        ("dwUIContext", ctypes.c_uint32),
        ("pSignatureSettings", ctypes.c_void_p),
    ]


_WINTRUST_ACTION_GENERIC_VERIFY_V2 = _GUID(
    0x00AAC56B,
    0xCD44,
    0x11D0,
    (ctypes.c_ubyte * 8)(0x8C, 0xC2, 0x00, 0xC0, 0x4F, 0xC2, 0x95, 0xEE),
)

_CRYPT32_CACHE = None
_WINTRUST_CACHE = None


def _require_windows() -> None:
    if sys.platform != "win32":
        raise DevError("Windows CryptoAPI operations require Windows.")


def _crypt32():
    global _CRYPT32_CACHE
    _require_windows()
    if _CRYPT32_CACHE is not None:
        return _CRYPT32_CACHE
    dll = ctypes.WinDLL("crypt32", use_last_error=True)

    dll.CertOpenStore.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_void_p,
    ]
    dll.CertOpenStore.restype = ctypes.c_void_p

    dll.CertCloseStore.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    dll.CertCloseStore.restype = ctypes.c_int

    dll.CertEnumCertificatesInStore.argtypes = [ctypes.c_void_p, ctypes.POINTER(_CERT_CONTEXT)]
    dll.CertEnumCertificatesInStore.restype = ctypes.POINTER(_CERT_CONTEXT)

    dll.CertFindCertificateInStore.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.POINTER(_CERT_CONTEXT),
    ]
    dll.CertFindCertificateInStore.restype = ctypes.POINTER(_CERT_CONTEXT)

    dll.CertFreeCertificateContext.argtypes = [ctypes.POINTER(_CERT_CONTEXT)]
    dll.CertFreeCertificateContext.restype = ctypes.c_int

    dll.CertDeleteCertificateFromStore.argtypes = [ctypes.POINTER(_CERT_CONTEXT)]
    dll.CertDeleteCertificateFromStore.restype = ctypes.c_int

    dll.CertAddCertificateContextToStore.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(_CERT_CONTEXT),
        ctypes.c_uint32,
        ctypes.c_void_p,
    ]
    dll.CertAddCertificateContextToStore.restype = ctypes.c_int

    dll.CertNameToStrW.argtypes = [
        ctypes.c_uint32,
        ctypes.POINTER(_CRYPTOAPI_BLOB),
        ctypes.c_uint32,
        ctypes.c_wchar_p,
        ctypes.c_uint32,
    ]
    dll.CertNameToStrW.restype = ctypes.c_uint32

    dll.CertGetCertificateContextProperty.argtypes = [
        ctypes.POINTER(_CERT_CONTEXT),
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    dll.CertGetCertificateContextProperty.restype = ctypes.c_int

    dll.CertGetEnhancedKeyUsage.argtypes = [
        ctypes.POINTER(_CERT_CONTEXT),
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    dll.CertGetEnhancedKeyUsage.restype = ctypes.c_int

    dll.PFXExportCertStoreEx.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(_CRYPTOAPI_BLOB),
        ctypes.c_wchar_p,
        ctypes.c_void_p,
        ctypes.c_uint32,
    ]
    dll.PFXExportCertStoreEx.restype = ctypes.c_int

    dll.CryptQueryObject.argtypes = [
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.c_void_p,
    ]
    dll.CryptQueryObject.restype = ctypes.c_int

    dll.CryptMsgGetParam.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    dll.CryptMsgGetParam.restype = ctypes.c_int

    dll.CryptMsgClose.argtypes = [ctypes.c_void_p]
    dll.CryptMsgClose.restype = ctypes.c_int

    _CRYPT32_CACHE = dll
    return dll


def _wintrust():
    global _WINTRUST_CACHE
    _require_windows()
    if _WINTRUST_CACHE is not None:
        return _WINTRUST_CACHE
    dll = ctypes.WinDLL("wintrust", use_last_error=True)
    dll.WinVerifyTrust.argtypes = [ctypes.c_void_p, ctypes.POINTER(_GUID), ctypes.POINTER(_WINTRUST_DATA)]
    dll.WinVerifyTrust.restype = ctypes.c_long
    _WINTRUST_CACHE = dll
    return dll


def _filetime_to_utc(ft: _FILETIME) -> datetime:
    ticks = (ft.dwHighDateTime << 32) | ft.dwLowDateTime
    return datetime.fromtimestamp((ticks - _FILETIME_EPOCH_TICKS) / 10_000_000.0, tz=timezone.utc)


def _name_to_str(dll, blob: _CRYPTOAPI_BLOB) -> str:
    size = dll.CertNameToStrW(_X509_ASN_ENCODING, ctypes.byref(blob), _CERT_NAME_STR_FLAGS, None, 0)
    if size <= 1:
        return ""
    buf = ctypes.create_unicode_buffer(size)
    dll.CertNameToStrW(_X509_ASN_ENCODING, ctypes.byref(blob), _CERT_NAME_STR_FLAGS, buf, size)
    return buf.value


def _has_prop(dll, ctx, prop_id: int) -> bool:
    cb = ctypes.c_uint32(0)
    return bool(dll.CertGetCertificateContextProperty(ctx, prop_id, None, ctypes.byref(cb)))


def _friendly_name(dll, ctx) -> str:
    cb = ctypes.c_uint32(0)
    if not dll.CertGetCertificateContextProperty(ctx, _CERT_FRIENDLY_NAME_PROP_ID, None, ctypes.byref(cb)):
        return ""
    if cb.value == 0:
        return ""
    buf = ctypes.create_string_buffer(cb.value)
    if not dll.CertGetCertificateContextProperty(ctx, _CERT_FRIENDLY_NAME_PROP_ID, buf, ctypes.byref(cb)):
        return ""
    return buf.raw[: cb.value].decode("utf-16-le", errors="replace").rstrip("\x00")


def _has_code_signing_eku(dll, ctx) -> bool:
    cb = ctypes.c_uint32(0)
    if not dll.CertGetEnhancedKeyUsage(ctx, 0, None, ctypes.byref(cb)) or cb.value == 0:
        return False
    buf = ctypes.create_string_buffer(cb.value)
    if not dll.CertGetEnhancedKeyUsage(ctx, 0, buf, ctypes.byref(cb)):
        return False
    usage = ctypes.cast(buf, ctypes.POINTER(_CTL_USAGE)).contents
    for i in range(usage.cUsageIdentifier):
        oid = usage.rgpszUsageIdentifier[i]
        if oid and oid.decode("ascii", errors="ignore") == CODE_SIGNING_OID:
            return True
    return False


def _open_current_user_my(dll, *, readonly: bool = True) -> int:
    flags = _CERT_SYSTEM_STORE_CURRENT_USER | (_CERT_STORE_READONLY_FLAG if readonly else 0)
    store = dll.CertOpenStore(_CERT_STORE_PROV_SYSTEM_W, 0, None, flags, ctypes.c_wchar_p("MY"))
    if not store:
        err = ctypes.get_last_error()
        raise DevError(f"Failed to open Windows CurrentUser\\My certificate store (Win32 error {err:#x}).")
    return store


def list_current_user_my_certs() -> List[WindowsCertificate]:
    """Enumerate all certificates in Windows CurrentUser\\My via crypt32.dll."""
    dll = _crypt32()
    store = _open_current_user_my(dll, readonly=True)
    certs: List[WindowsCertificate] = []
    ctx = ctypes.POINTER(_CERT_CONTEXT)()
    try:
        while True:
            ctx = dll.CertEnumCertificatesInStore(store, ctx)
            if not ctx:
                break
            info = ctx.contents.pCertInfo.contents
            der = ctypes.string_at(ctx.contents.pbCertEncoded, ctx.contents.cbCertEncoded)
            certs.append(
                WindowsCertificate(
                    subject=_name_to_str(dll, info.Subject),
                    issuer=_name_to_str(dll, info.Issuer),
                    thumbprint=hashlib.sha1(der).hexdigest().upper(),
                    friendly_name=_friendly_name(dll, ctx),
                    has_private_key=(
                        _has_prop(dll, ctx, _CERT_KEY_PROV_INFO_PROP_ID)
                        or _has_prop(dll, ctx, _CERT_KEY_CONTEXT_PROP_ID)
                        or _has_prop(dll, ctx, _CERT_NCRYPT_KEY_HANDLE_PROP_ID)
                    ),
                    not_after_utc=_filetime_to_utc(info.NotAfter),
                    code_signing=_has_code_signing_eku(dll, ctx),
                    der_bytes=der,
                )
            )
    finally:
        if ctx:
            dll.CertFreeCertificateContext(ctx)
        dll.CertCloseStore(store, 0)
    return certs


def _find_cert_by_thumbprint(dll, store: int, thumbprint: str):
    digest = bytes.fromhex(thumbprint.replace(" ", ""))
    buf = ctypes.create_string_buffer(digest, len(digest))
    blob = _CRYPTOAPI_BLOB(len(digest), ctypes.cast(buf, ctypes.c_void_p))
    return dll.CertFindCertificateInStore(store, _ENCODING, 0, _CERT_FIND_SHA1_HASH, ctypes.byref(blob), None)


def export_pfx_bytes(thumbprint: str, password: str) -> bytes:
    """Export a CurrentUser\\My certificate and private key as PKCS#12 bytes without passing passwords via argv."""
    dll = _crypt32()
    store = _open_current_user_my(dll, readonly=True)
    mem_store = None
    ctx = None
    try:
        ctx = _find_cert_by_thumbprint(dll, store, thumbprint)
        if not ctx:
            raise DevError(f"Certificate {thumbprint} was not found in CurrentUser\\My.")
        mem_store = dll.CertOpenStore(_CERT_STORE_PROV_MEMORY, 0, None, 0, None)
        if not mem_store:
            raise DevError(f"Failed to allocate memory certificate store (Win32 error {ctypes.get_last_error():#x}).")
        if not dll.CertAddCertificateContextToStore(mem_store, ctx, _CERT_STORE_ADD_ALWAYS, None):
            raise DevError(f"Failed to stage certificate for PFX export (Win32 error {ctypes.get_last_error():#x}).")
        flags = _EXPORT_PRIVATE_KEYS | _REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY
        blob = _CRYPTOAPI_BLOB(0, None)
        if not dll.PFXExportCertStoreEx(mem_store, ctypes.byref(blob), password, None, flags):
            raise PermissionError(
                f"PFXExportCertStoreEx failed for {thumbprint} (Win32 error {ctypes.get_last_error():#x})."
            )
        buf = ctypes.create_string_buffer(blob.cbData)
        blob.pbData = ctypes.cast(buf, ctypes.c_void_p)
        if not dll.PFXExportCertStoreEx(mem_store, ctypes.byref(blob), password, None, flags):
            raise PermissionError(
                f"PFXExportCertStoreEx failed for {thumbprint} (Win32 error {ctypes.get_last_error():#x})."
            )
        return buf.raw[: blob.cbData]
    finally:
        if ctx:
            dll.CertFreeCertificateContext(ctx)
        if mem_store:
            dll.CertCloseStore(mem_store, 0)
        dll.CertCloseStore(store, 0)


def delete_cert_from_current_user_my(thumbprint: str) -> None:
    """Remove a certificate from Windows CurrentUser\\My via crypt32.dll."""
    dll = _crypt32()
    store = _open_current_user_my(dll, readonly=False)
    try:
        ctx = _find_cert_by_thumbprint(dll, store, thumbprint)
        if not ctx:
            return
        # CertDeleteCertificateFromStore always frees ctx.
        if not dll.CertDeleteCertificateFromStore(ctx):
            err = ctypes.get_last_error()
            raise DevError(f"Failed to delete certificate {thumbprint} from CurrentUser\\My (Win32 error {err:#x}).")
    finally:
        dll.CertCloseStore(store, 0)


def create_self_signed_shell_cert(work_dir: Path) -> WindowsCertificate:
    """Create a 5-year RSA-3072 CN=Span code-signing certificate in CurrentUser\\My via certreq.exe."""
    _require_windows()
    work_dir.mkdir(parents=True, exist_ok=True)
    inf_path = work_dir / "spantui-shell-cert.inf"
    cer_path = work_dir / "spantui-shell-cert.cer"
    inf_path.write_text(
        "[Version]\n"
        'Signature="$Windows NT$"\n'
        "\n"
        "[NewRequest]\n"
        f'Subject = "{SHELL_CERT_SUBJECT}"\n'
        f'FriendlyName = "{SHELL_CERT_FRIENDLY_NAME}"\n'
        "KeyAlgorithm = RSA\n"
        "KeyLength = 3072\n"
        "HashAlgorithm = SHA256\n"
        'ProviderName = "Microsoft Software Key Storage Provider"\n'
        "KeyUsage = 0x80\n"
        "Exportable = TRUE\n"
        "MachineKeySet = FALSE\n"
        "RequestType = Cert\n"
        "ValidityPeriod = Years\n"
        "ValidityPeriodUnits = 5\n"
        "\n"
        "[Extensions]\n"
        f'2.5.29.37 = "{{text}}{CODE_SIGNING_OID}"\n'
        '2.5.29.19 = "{text}"\n',
        encoding="ascii",
    )
    sys_root = Path(os.environ.get("SystemRoot") or r"C:\Windows")
    certreq = sys_root / "System32" / "certreq.exe"
    run_cmd([str(certreq if certreq.is_file() else "certreq.exe"), "-new", "-user", "-q", str(inf_path), str(cer_path)])
    return select_shell_signing_cert(list_current_user_my_certs())


def verify_authenticode_signature(path: Path, *, expected_subject_prefix: str = "") -> str:
    """Verify a PE file's Authenticode signature via WinVerifyTrust and return the signer Subject."""
    dll = _crypt32()
    wt = _wintrust()
    resolved = str(path.resolve())

    file_info = _WINTRUST_FILE_INFO()
    file_info.cbStruct = ctypes.sizeof(_WINTRUST_FILE_INFO)
    file_info.pcwszFilePath = resolved

    wtd = _WINTRUST_DATA()
    wtd.cbStruct = ctypes.sizeof(_WINTRUST_DATA)
    wtd.dwUIChoice = _WTD_UI_NONE
    wtd.fdwRevocationChecks = _WTD_REVOKE_NONE
    wtd.dwUnionChoice = _WTD_CHOICE_FILE
    wtd.pFile = ctypes.pointer(file_info)
    wtd.dwStateAction = _WTD_STATEACTION_VERIFY

    action = _WINTRUST_ACTION_GENERIC_VERIFY_V2
    status = wt.WinVerifyTrust(_INVALID_HANDLE_VALUE, ctypes.byref(action), ctypes.byref(wtd))
    try:
        if status != 0:
            raise DevError(f"Authenticode signature verification failed for {path.name} (status {status & 0xFFFFFFFF:#x}).")
    finally:
        wtd.dwStateAction = _WTD_STATEACTION_CLOSE
        wt.WinVerifyTrust(_INVALID_HANDLE_VALUE, ctypes.byref(action), ctypes.byref(wtd))

    encoding = ctypes.c_uint32(0)
    content_type = ctypes.c_uint32(0)
    format_type = ctypes.c_uint32(0)
    hstore = ctypes.c_void_p(0)
    hmsg = ctypes.c_void_p(0)
    ok = dll.CryptQueryObject(
        _CERT_QUERY_OBJECT_FILE,
        ctypes.c_wchar_p(resolved),
        _CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
        _CERT_QUERY_FORMAT_FLAG_BINARY,
        0,
        ctypes.byref(encoding),
        ctypes.byref(content_type),
        ctypes.byref(format_type),
        ctypes.byref(hstore),
        ctypes.byref(hmsg),
        None,
    )
    if not ok or not hstore.value or not hmsg.value:
        raise DevError(f"Could not read embedded Authenticode certificate for {path.name}.")

    ctx = None
    try:
        cb = ctypes.c_uint32(0)
        if not dll.CryptMsgGetParam(hmsg, _CMSG_SIGNER_INFO_PARAM, 0, None, ctypes.byref(cb)) or cb.value == 0:
            raise DevError(f"Could not read signer info size for {path.name}.")
        buf = ctypes.create_string_buffer(cb.value)
        if not dll.CryptMsgGetParam(hmsg, _CMSG_SIGNER_INFO_PARAM, 0, buf, ctypes.byref(cb)):
            raise DevError(f"Could not read signer info for {path.name}.")
        signer = ctypes.cast(buf, ctypes.POINTER(_CMSG_SIGNER_INFO)).contents
        query_info = _CERT_INFO()
        query_info.Issuer = signer.Issuer
        query_info.SerialNumber = signer.SerialNumber
        ctx = dll.CertFindCertificateInStore(
            hstore, _ENCODING, 0, _CERT_FIND_SUBJECT_CERT, ctypes.byref(query_info), None
        )
        if not ctx:
            raise DevError(f"Could not locate signer certificate for {path.name}.")
        subject = _name_to_str(dll, ctx.contents.pCertInfo.contents.Subject)
    finally:
        if ctx:
            dll.CertFreeCertificateContext(ctx)
        dll.CryptMsgClose(hmsg)
        dll.CertCloseStore(hstore, 0)

    if expected_subject_prefix and not subject.startswith(expected_subject_prefix):
        raise DevError(
            f"Unexpected Authenticode signer for {path.name}: {subject!r} (expected {expected_subject_prefix!r})."
        )
    return subject
