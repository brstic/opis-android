package com.opis.diag

import com.opis.diag.usb.UsbLink

/** Thin JNI surface over the portable OPIS engine (libopis.so). Called from one worker thread only. */
object Native {
    init { System.loadLibrary("opis") }

    external fun nativeRegister(usb: UsbLink, cb: NativeCallbacks)
    external fun nativeSetup(packPaths: String, keyFile: String, reportDir: String): String
    external fun nativeKeyCount(): Int
    /** OpenPort 2.0 over USB (the Op2Usb link registered above). */
    external fun nativeConnect(): Boolean
    /** The byte link an ELM327 / vLinker is reached through (null clears it). */
    external fun nativeSetLink(link: UsbLink?)
    /** Talk to an ELM327 over the link; its version text, or "" when nothing answered. */
    external fun nativeConnectElm(): String
    /** The units the last scan left out with this adapter: {why, units[]}. */
    external fun nativeScanSkipped(): String
    /** DoIP over the link set with nativeSetLink: the gateway's address (hex), or "" when the car refused. */
    external fun nativeConnectDoip(tester: Int): String
    external fun nativeNoBus(): Boolean
    external fun nativeIsStn(): Boolean
    /** Demo mode: a simulated car answers. */
    /** Demo mode with the bundled demo data pack; returns the vehicle as JSON. */
    external fun nativeUseSimulator(demoPack: String): String
    external fun nativeDisconnect()
    external fun nativeLoadPack(path: String): Boolean
    external fun nativeDetect(): String
    external fun nativeScan(): String
    external fun nativeClearAll()
    external fun nativeModules(): String
    external fun nativeUnit(moduleIndex: Int): String
    external fun nativeClearUnit(moduleIndex: Int): Boolean
    external fun nativeFunctions(moduleIndex: Int, filter: String): String
    external fun nativeInputs(moduleIndex: Int, entry: Int): String
    external fun nativeRun(moduleIndex: Int, entry: Int, nums: DoubleArray?, texts: Array<String>?): Boolean
    external fun nativeLive(moduleIndex: Int, sel: IntArray?, rounds: Int)
    external fun nativeReadValues(moduleIndex: Int, sel: IntArray): String
    external fun nativeStop()
    /** Long coding of one function, field by field (JSON: ok, raw, fields with choices). */
    external fun nativeCodingRead(moduleIndex: Int, entry: Int): String
    /** Writes that coding with the given fields changed; the log shows what changed and the read-back. */
    external fun nativeCodingWrite(moduleIndex: Int, entry: Int, fields: IntArray, values: LongArray, texts: Array<String?>): Boolean
    /** Every editable coding of the units that answer, as JSON (opis-coding-backup-1); "" if none was read. */
    external fun nativeBackupCoding(): String
    /** Generic OBD-II: the emission units with status, readiness, codes, freeze frame, information and their live PIDs. */
    /** The emission part of the last whole-car check (no new requests), same form as nativeObdRead. */
    external fun nativeObdScan(): String
    external fun nativeObdRead(): String
    /** OBD live values of one emission unit. */
    external fun nativeObdLive(ecu: Int, pids: IntArray): String
    /** OBD mode 04 to every emission unit: how many confirmed. */
    external fun nativeObdClear(): Int
    /** One coding of a backup against the unit; write puts it back. {result 0 same / 1 differs or written / -1, diff, module}. */
    external fun nativeCodingRaw(mi: Int, entry: Int, rawHex: String, write: Boolean): String
    external fun nativeRestoreCoding(module: String, addr: Int, entry: String, raw: String, write: Boolean): String
    /** VW security access (login) code of one unit; a negative code forgets it. */
    external fun nativeSetLogin(moduleIndex: Int, code: Int)
    /** Online authorization (SFD), car side: state of the unit, its challenge, handing it the token, ending the unlock. */
    external fun nativePvdStatus(moduleIndex: Int): String
    external fun nativePvdChallenge(moduleIndex: Int, requestType: Int): String
    external fun nativePvdUnlock(moduleIndex: Int, tokenHex: String): String
    external fun nativePvdLock(moduleIndex: Int): String
    external fun nativeJobs(): String
    external fun nativeJobInputs(id: String): String
    external fun nativeRunJob(id: String, nums: DoubleArray?, texts: Array<String>?): Boolean
    external fun nativeVin(): String
    external fun nativeReportHtml(): String
    external fun nativeSetRedactVin(on: Boolean)
    external fun nativeStartRecord(path: String): Boolean
    external fun nativeStopRecord()
    external fun nativeReplay(path: String): String
}
