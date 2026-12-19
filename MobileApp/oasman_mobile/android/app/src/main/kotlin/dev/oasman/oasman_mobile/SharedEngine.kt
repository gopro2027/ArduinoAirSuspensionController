package dev.oasman.oasman_mobile

import android.content.ComponentName
import android.content.Context
import android.content.pm.PackageManager
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.embedding.engine.FlutterEngineCache
import io.flutter.embedding.engine.dart.DartExecutor
import io.flutter.plugin.common.MethodChannel

/** One Flutter engine (one BLE link) shared by the phone UI and the Android Auto screen. */
object SharedEngine {
    const val ID = "oasman"
    private const val CAR_CHANNEL = "dev.oasman.oasman_mobile/car"

    var activityCount = 0
    var carSessionActive = false

    var carChannel: MethodChannel? = null
        private set
    /** Latest status pushed by lib/car_bridge.dart. */
    var carState: Map<*, *> = emptyMap<String, String>()
        private set
    var onCarState: (() -> Unit)? = null

    fun obtain(context: Context): FlutterEngine {
        FlutterEngineCache.getInstance().get(ID)?.let { return it }
        val app = context.applicationContext
        val engine = FlutterEngine(app)
        carChannel = MethodChannel(engine.dartExecutor.binaryMessenger, CAR_CHANNEL).apply {
            setMethodCallHandler { call, result ->
                when (call.method) {
                    "state" -> {
                        carState = call.arguments as? Map<*, *> ?: emptyMap<String, String>()
                        onCarState?.invoke()
                        result.success(null)
                    }
                    "isEnabled" -> result.success(
                        app.packageManager.getComponentEnabledSetting(carService(app)) !=
                            PackageManager.COMPONENT_ENABLED_STATE_DISABLED
                    )
                    "setEnabled" -> {
                        // DEFAULT = the manifest's enabled state, so Android Auto is on unless turned off here.
                        val state = if (call.arguments == true) PackageManager.COMPONENT_ENABLED_STATE_DEFAULT
                        else PackageManager.COMPONENT_ENABLED_STATE_DISABLED
                        app.packageManager.setComponentEnabledSetting(carService(app), state, PackageManager.DONT_KILL_APP)
                        result.success(null)
                    }
                    else -> result.notImplemented()
                }
            }
        }
        engine.dartExecutor.executeDartEntrypoint(DartExecutor.DartEntrypoint.createDefault())
        FlutterEngineCache.getInstance().put(ID, engine)
        return engine
    }

    /** Disabling this component is what hides the app from Android Auto. */
    private fun carService(context: Context) = ComponentName(context, OasCarAppService::class.java)

    /** Destroy the engine (dropping BLE) once neither the phone UI nor the car uses it, as before Android Auto. */
    fun releaseIfUnused() {
        if (activityCount > 0 || carSessionActive) return
        val engine = FlutterEngineCache.getInstance().get(ID) ?: return
        FlutterEngineCache.getInstance().remove(ID)
        carChannel = null
        carState = emptyMap<String, String>()
        engine.destroy()
    }
}
