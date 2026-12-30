package dev.oasman.oasman_mobile

import android.content.Intent
import android.content.pm.ApplicationInfo
import android.os.Handler
import android.os.Looper
import androidx.car.app.CarAppService
import androidx.car.app.CarContext
import androidx.car.app.CarToast
import androidx.car.app.Screen
import androidx.car.app.Session
import androidx.car.app.model.Action
import androidx.car.app.model.Header
import androidx.car.app.model.ItemList
import androidx.car.app.model.ListTemplate
import androidx.car.app.model.MessageTemplate
import androidx.car.app.model.Row
import androidx.car.app.model.Template
import androidx.car.app.validation.HostValidator
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import io.flutter.plugin.common.MethodChannel

/** Android Auto entry point: live pressures + preset buttons, driven by lib/car_bridge.dart. */
class OasCarAppService : CarAppService() {
    override fun createHostValidator(): HostValidator =
        if (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
            HostValidator.ALLOW_ALL_HOSTS_VALIDATOR
        } else {
            HostValidator.Builder(applicationContext)
                .addAllowedHosts(androidx.car.app.R.array.hosts_allowlist_sample)
                .build()
        }

    override fun onCreateSession(): Session = OasCarSession()
}

class OasCarSession : Session() {
    init {
        lifecycle.addObserver(object : DefaultLifecycleObserver {
            override fun onDestroy(owner: LifecycleOwner) {
                SharedEngine.carSessionActive = false
                SharedEngine.releaseIfUnused()
            }
        })
    }

    override fun onCreateScreen(intent: Intent): Screen {
        SharedEngine.carSessionActive = true
        SharedEngine.obtain(carContext) // starts the app headless if the phone UI isn't open
        return PresetsScreen(carContext)
    }
}

class PresetsScreen(carContext: CarContext) : Screen(carContext) {
    private val handler = Handler(Looper.getMainLooper())
    private var refreshQueued = false

    init {
        lifecycle.addObserver(object : DefaultLifecycleObserver {
            override fun onStart(owner: LifecycleOwner) {
                SharedEngine.onCarState = ::queueRefresh
                invalidate()
            }

            override fun onStop(owner: LifecycleOwner) {
                SharedEngine.onCarState = null
                handler.removeCallbacksAndMessages(null)
                refreshQueued = false
            }
        })
    }

    // Status arrives several times a second and the host throttles template updates.
    private fun queueRefresh() {
        if (refreshQueued) return
        refreshQueued = true
        handler.postDelayed({
            refreshQueued = false
            invalidate()
        }, 1000)
    }

    override fun onGetTemplate(): Template {
        val state = SharedEngine.carState
        val status = Row.Builder().setTitle(state["status"] as? String ?: "Starting…")
        (state["pressures"] as? String)?.let { status.addText(it) }
        (state["tank"] as? String)?.let { status.addText(it) }
        if (state["connected"] == false) {
            if (state["paired"] == true) {
                status.addText("Tap to reconnect")
                status.setOnClickListener { callApp(carContext, "reconnect", null, "Searching for manifold…") }
            } else {
                // Play rule VI-1: anything that sends the driver to the phone must say only when it's safe.
                status.addText("Only when safely parked, pair one in the phone app")
            }
        }
        val list = ItemList.Builder().addItem(status.build())
        for (preset in 1..5) {
            list.addItem(
                Row.Builder().setTitle("Preset $preset")
                    .setOnClickListener { onPresetClicked(preset) }
                    .build()
            )
        }
        return ListTemplate.Builder()
            .setHeader(Header.Builder().setTitle("OASMan").setStartHeaderAction(Action.APP_ICON).build())
            .setSingleList(list.build())
            .build()
    }

    private fun onPresetClicked(preset: Int) {
        if (preset == 1) {
            screenManager.push(ConfirmAirOutScreen(carContext) { loadPreset(carContext, 1) })
        } else {
            loadPreset(carContext, preset)
        }
    }
}

/** Same confirmation the phone's Load button shows for preset 1. */
class ConfirmAirOutScreen(carContext: CarContext, private val onConfirm: () -> Unit) : Screen(carContext) {
    override fun onGetTemplate(): Template =
        MessageTemplate.Builder("Preset 1 is typically air out. Please verify your car is not moving.")
            .setHeader(Header.Builder().setTitle("Air out?").setStartHeaderAction(Action.BACK).build())
            .addAction(
                Action.Builder().setTitle("Confirm").setOnClickListener {
                    screenManager.pop()
                    onConfirm()
                }.build()
            )
            .addAction(Action.Builder().setTitle("Cancel").setOnClickListener { screenManager.pop() }.build())
            .build()
}

private fun loadPreset(carContext: CarContext, preset: Int) =
    callApp(carContext, "loadPreset", preset, "Loading preset $preset")

/** Runs [method] in lib/car_bridge.dart and toasts its error message, or [okToast] on success. */
private fun callApp(carContext: CarContext, method: String, args: Any?, okToast: String) {
    val channel = SharedEngine.carChannel ?: return
    channel.invokeMethod(method, args, object : MethodChannel.Result {
        override fun success(result: Any?) = toast(carContext, result as? String ?: okToast)
        override fun error(code: String, message: String?, details: Any?) = toast(carContext, message ?: code)
        override fun notImplemented() = toast(carContext, "OASMan is still starting")
    })
}

private fun toast(carContext: CarContext, text: String) =
    CarToast.makeText(carContext, text, CarToast.LENGTH_SHORT).show()
