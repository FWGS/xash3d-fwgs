package su.xash.engine

import android.app.Application
import android.os.StrictMode

class MainApplication : Application() {
	override fun onCreate() {
		super.onCreate()

		if (BuildConfig.DEBUG) {
			// enable strict mode to detect memory leaks etc.
			StrictMode.enableDefaults()
		}
	}
}
