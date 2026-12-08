package fr.rtkc.rover

/**
 * Cœur commun du rover (Rust, `librover_android.so`, crate `espace-rover/rover-android`) : lecture du
 * NMEA, client NTRIP, redistribution du NMEA en TCP. La liaison avec le récepteur est ouverte ici,
 * côté application ; ses octets passent par [nativeFeed] et les corrections reviennent par
 * [nativeDrain]. Une poignée nulle veut dire « arrêté » ; [nativeLastError] dit pourquoi.
 */
object Core {
    init {
        System.loadLibrary("rover_android")
    }

    @JvmStatic external fun nativeStart(config: String, dir: String): Long
    @JvmStatic external fun nativeAttach(h: Long): Boolean
    @JvmStatic external fun nativeFeed(h: Long, data: ByteArray, len: Int): Boolean
    @JvmStatic external fun nativeDrain(h: Long, timeoutMs: Int): ByteArray?
    @JvmStatic external fun nativeDetach(h: Long)
    @JvmStatic external fun nativeStatus(h: Long): String?
    @JvmStatic external fun nativePosition(h: Long): String?
    @JvmStatic external fun nativeStop(h: Long)
    @JvmStatic external fun nativeLastError(): String?
    /** Relevé (`espace-rover/releve`, opérations JSON `{"op": …}`), utilisable rover arrêté. */
    @JvmStatic external fun nativeReleve(request: String): String?
}
