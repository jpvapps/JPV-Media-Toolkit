package com.jpvapps.mediatoolkit

import android.Manifest
import android.app.Activity
import android.content.ContentValues
import android.content.Intent
import android.content.pm.PackageManager
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.os.StatFs
import android.provider.DocumentsContract
import android.provider.MediaStore
import android.provider.OpenableColumns
import android.view.DragEvent
import android.view.View
import android.view.WindowManager
import androidx.core.content.FileProvider
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import java.io.File
import java.io.FileInputStream
import java.util.concurrent.Executors

/**
 * Platform side of JPV Media Toolkit ("jpv.media_toolkit/platform"), adapted
 * from JPV Video Editor 1.1.0: file picker without cache copies (any file type,
 * so unknown and damaged files can be inspected), "Open with" / "Share",
 * MediaStore publishing, Storage Access Framework "Save as", sharing, the job
 * foreground service and permissions. Originals are only ever read.
 */
class MainActivity : FlutterActivity() {
    private lateinit var channel: MethodChannel
    private val io = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())
    private var pickResult: MethodChannel.Result? = null
    private var saveResult: MethodChannel.Result? = null
    private var saveSource: File? = null
    private var pendingPickIntent: Intent? = null
    private var initial: List<String> = emptyList()

    companion object {
        const val REQ_PICK = 4101
        const val REQ_PERM_MEDIA = 4102
        const val REQ_SAVE = 4105
        const val REQ_PERM_NOTIF = 4104
    }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        channel = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, "jpv.media_toolkit/platform")
        channel.setMethodCallHandler { call, result -> handle(call, result) }
        // "Open with" / "Share" at launch
        io.execute {
            val files = filesFromIntent(intent)
            main.post { initial = files }
        }
    }

    // ------------------------------------------------------------ drag and drop
    // Files dragged from another app (split screen, freeform windows, Samsung
    // DeX, ChromeOS). The drop permission is held until every file has been
    // resolved or copied, then released; Flutter receives real file paths and
    // the drop position (logical pixels).
    private var lastHover = 0L

    override fun onPostResume() {
        super.onPostResume()
        val listener = View.OnDragListener { v, e -> onDrag(v, e) }
        // replaces any listener a plugin installed on the Flutter view
        findViewById<View>(FLUTTER_VIEW_ID)?.setOnDragListener(listener)
        findViewById<View>(android.R.id.content)?.setOnDragListener(listener)
    }

    private fun acceptsDrag(e: DragEvent): Boolean {
        val d = e.clipDescription ?: return false
        // any file: the toolkit also inspects unknown, damaged and protected files
        return d.mimeTypeCount > 0
    }

    private fun onDrag(v: View, e: DragEvent): Boolean {
        val density = resources.displayMetrics.density
        val loc = IntArray(2)
        v.getLocationInWindow(loc)
        fun pos() = mapOf("x" to ((e.x + loc[0]) / density).toDouble(), "y" to ((e.y + loc[1]) / density).toDouble())
        when (e.action) {
            DragEvent.ACTION_DRAG_STARTED -> return acceptsDrag(e)
            DragEvent.ACTION_DRAG_ENTERED, DragEvent.ACTION_DRAG_LOCATION -> {
                val now = System.currentTimeMillis()
                if (now - lastHover > 50) {
                    lastHover = now
                    channel.invokeMethod("dragHover", pos())
                }
                return true
            }
            DragEvent.ACTION_DRAG_EXITED, DragEvent.ACTION_DRAG_ENDED -> {
                channel.invokeMethod("dragExit", null)
                return true
            }
            DragEvent.ACTION_DROP -> {
                val clip = e.clipData ?: return false
                val perms = if (Build.VERSION.SDK_INT >= 24) requestDragAndDropPermissions(e) else null
                val uris = (0 until clip.itemCount).mapNotNull { clip.getItemAt(it).uri }
                val at = pos()
                if (uris.isEmpty()) {
                    perms?.release()
                    return false
                }
                io.execute {
                    // persist = true keeps access across restarts when the source allows it
                    val paths = try {
                        uris.mapNotNull { u -> try { resolveOrCopy(u, persist = true) } catch (_: Exception) { null } }
                    } finally {
                        main.post { perms?.release() }
                    }
                    main.post {
                        channel.invokeMethod("filesDropped", mapOf("files" to paths, "x" to at["x"], "y" to at["y"], "failed" to (uris.size - paths.size)))
                    }
                }
                return true
            }
        }
        return false
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        io.execute {
            val files = filesFromIntent(intent)
            if (files.isNotEmpty()) main.post { channel.invokeMethod("filesOpened", files) }
        }
    }

    private fun handle(call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "initialFiles" -> {
                result.success(initial)
                initial = emptyList()
            }
            "pickMedia" -> pickMedia(call, result)
            "publishToGallery" -> {
                val path = call.argument<String>("path")!!
                val mime = call.argument<String>("mime") ?: "video/mp4"
                val folder = call.argument<String>("folder") ?: "JPV Media Toolkit"
                io.execute {
                    try {
                        val uri = publish(File(path), mime, folder)
                        main.post { result.success(uri) }
                    } catch (e: Exception) {
                        main.post { result.error("publish", e.message, null) }
                    }
                }
            }
            "share" -> {
                try {
                    val f = File(call.argument<String>("path")!!)
                    val uri = FileProvider.getUriForFile(this, "$packageName.files", f)
                    val send = Intent(Intent.ACTION_SEND).apply {
                        type = call.argument<String>("mime") ?: "video/mp4"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    startActivity(Intent.createChooser(send, null))
                    result.success(true)
                } catch (e: Exception) {
                    result.error("share", e.message, null)
                }
            }
            "jobServiceStart" -> {
                JobService.start(this, call.argument<String>("title") ?: "Processing")
                result.success(null)
            }
            "jobServiceUpdate" -> {
                JobService.update(this, call.argument<String>("text") ?: "", call.argument<Int>("percent") ?: 0)
                result.success(null)
            }
            "jobServiceStop" -> {
                JobService.stop(this)
                result.success(null)
            }
            "keepScreenOn" -> {
                if (call.argument<Boolean>("on") == true) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                result.success(null)
            }
            "freeSpace" -> {
                try {
                    var f = File(call.argument<String>("path")!!)
                    while (!f.exists() && f.parentFile != null) f = f.parentFile!!
                    result.success(StatFs(f.path).availableBytes)
                } catch (e: Exception) {
                    result.success(null)
                }
            }
            "saveAs" -> saveAs(call, result)
            "openUrl" -> {
                try {
                    val u = Uri.parse(call.argument<String>("url")!!)
                    if (u.scheme == "https") startActivity(Intent(Intent.ACTION_VIEW, u))
                    result.success(null)
                } catch (e: Exception) {
                    result.success(null)
                }
            }
            "openWith" -> {
                try {
                    val f = File(call.argument<String>("path")!!)
                    val uri = FileProvider.getUriForFile(this, "$packageName.files", f)
                    val view = Intent(Intent.ACTION_VIEW).apply {
                        setDataAndType(uri, call.argument<String>("mime") ?: "*/*")
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    startActivity(Intent.createChooser(view, null))
                    result.success(true)
                } catch (e: Exception) {
                    result.error("open", e.message, null)
                }
            }
            "requestNotifications" -> {
                if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                    requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), REQ_PERM_NOTIF)
                }
                result.success(null)
            }
            else -> result.notImplemented()
        }
    }

    // ------------------------------------------------------------ SAF "Save as"
    // Copies a finished, validated output to a location the user chooses with
    // the system dialog (SD card, USB drive, cloud folder of their choice).
    // The copy is verified by size; the app's own output stays untouched.
    private fun saveAs(call: MethodCall, result: MethodChannel.Result) {
        if (saveResult != null) {
            result.error("busy", "A save dialog is already open", null)
            return
        }
        val f = File(call.argument<String>("path")!!)
        if (!f.isFile) {
            result.error("missing", "The file does not exist", null)
            return
        }
        saveResult = result
        saveSource = f
        val intent = Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = call.argument<String>("mime") ?: "application/octet-stream"
            putExtra(Intent.EXTRA_TITLE, f.name)
        }
        startActivityForResult(intent, REQ_SAVE)
    }

    private fun onSaveResult(resultCode: Int, data: Intent?) {
        val r = saveResult ?: return
        val src = saveSource
        saveResult = null
        saveSource = null
        val uri = data?.data
        if (resultCode != Activity.RESULT_OK || uri == null || src == null) {
            r.success(null)
            return
        }
        io.execute {
            try {
                var n = 0L
                contentResolver.openOutputStream(uri, "w")!!.use { out ->
                    FileInputStream(src).use { inp -> n = inp.copyTo(out, 1 shl 20) }
                }
                if (n != src.length()) throw IllegalStateException("incomplete copy ($n of ${src.length()} bytes)")
                main.post { r.success(uri.toString()) }
            } catch (e: Exception) {
                try {
                    DocumentsContract.deleteDocument(contentResolver, uri)
                } catch (_: Exception) {
                }
                main.post { r.error("save", e.message, null) }
            }
        }
    }

    // ------------------------------------------------------------ picker
    private fun mediaPermissions(): Array<String> =
        if (Build.VERSION.SDK_INT >= 33) arrayOf(Manifest.permission.READ_MEDIA_VIDEO, Manifest.permission.READ_MEDIA_AUDIO, Manifest.permission.READ_MEDIA_IMAGES)
        else arrayOf(Manifest.permission.READ_EXTERNAL_STORAGE)

    private fun pickMedia(call: MethodCall, result: MethodChannel.Result) {
        if (pickResult != null) {
            result.error("busy", "A picker is already open", null)
            return
        }
        pickResult = result
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            putExtra(Intent.EXTRA_MIME_TYPES, (call.argument<List<String>>("mimeTypes") ?: listOf("*/*")).toTypedArray())
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, call.argument<Boolean>("multiple") ?: true)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
        }
        // Read-media permission lets the toolkit read files in place (no copy). If it
        // is refused, picked files are copied into the app's own storage instead.
        val missing = mediaPermissions().filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isNotEmpty()) {
            pendingPickIntent = intent
            requestPermissions(missing.toTypedArray(), REQ_PERM_MEDIA)
        } else {
            startActivityForResult(intent, REQ_PICK)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        when (requestCode) {
            REQ_PERM_MEDIA -> {
                val i = pendingPickIntent
                pendingPickIntent = null
                if (i != null) startActivityForResult(i, REQ_PICK)
            }
        }
    }

    @Deprecated("Activity result API of FlutterActivity")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_SAVE) {
            onSaveResult(resultCode, data)
            return
        }
        if (requestCode != REQ_PICK) return
        val r = pickResult ?: return
        pickResult = null
        if (resultCode != Activity.RESULT_OK || data == null) {
            r.success(emptyList<String>())
            return
        }
        val uris = mutableListOf<Uri>()
        data.clipData?.let { cd -> for (i in 0 until cd.itemCount) uris.add(cd.getItemAt(i).uri) }
        if (uris.isEmpty()) data.data?.let { uris.add(it) }
        io.execute {
            try {
                val paths = uris.mapNotNull { resolveOrCopy(it, persist = true) }
                main.post { r.success(paths) }
            } catch (e: Exception) {
                main.post { r.error("pick", e.message, null) }
            }
        }
    }

    private fun filesFromIntent(i: Intent?): List<String> {
        if (i == null) return emptyList()
        val uris = mutableListOf<Uri>()
        when (i.action) {
            Intent.ACTION_VIEW -> i.data?.let { uris.add(it) }
            Intent.ACTION_SEND -> (if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java) else @Suppress("DEPRECATION") i.getParcelableExtra<Uri>(Intent.EXTRA_STREAM))?.let { uris.add(it) }
            Intent.ACTION_SEND_MULTIPLE -> (if (Build.VERSION.SDK_INT >= 33) i.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri::class.java) else @Suppress("DEPRECATION") i.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM))?.let { uris.addAll(it) }
        }
        return uris.mapNotNull { resolveOrCopy(it, persist = false) }
    }

    /** A real, readable file path for the URI, else a copy in files/imported (persistent). */
    private fun resolveOrCopy(uri: Uri, persist: Boolean): String? {
        if (persist) {
            try {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } catch (_: Exception) {
            }
        }
        if (uri.scheme == "file") uri.path?.let { if (File(it).canRead()) return it }
        realPath(uri)?.let { if (File(it).canRead()) return it }
        // copy (once per name + size) into the app's own persistent storage
        var name = "media"
        var size = -1L
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
            if (c.moveToFirst()) {
                name = c.getString(0) ?: name
                if (!c.isNull(1)) size = c.getLong(1)
            }
        }
        val dir = File(filesDir, "imported").apply { mkdirs() }
        val safe = name.replace(Regex("[\\\\/:*?\"<>|]"), "_")
        var out = File(dir, safe)
        if (out.exists() && size >= 0 && out.length() == size) return out.path
        var n = 2
        while (out.exists()) out = File(dir, safe.substringBeforeLast('.') + "_" + (n++) + "." + safe.substringAfterLast('.', "bin"))
        contentResolver.openInputStream(uri)?.use { input -> out.outputStream().use { input.copyTo(it, 1 shl 20) } } ?: return null
        return out.path
    }

    private fun realPath(uri: Uri): String? {
        try {
            if (DocumentsContract.isDocumentUri(this, uri)) {
                val id = DocumentsContract.getDocumentId(uri)
                when (uri.authority) {
                    "com.android.externalstorage.documents" -> {
                        val parts = id.split(":", limit = 2)
                        if (parts[0].equals("primary", true)) return Environment.getExternalStorageDirectory().path + "/" + parts.getOrElse(1) { "" }
                        return "/storage/${parts[0]}/${parts.getOrElse(1) { "" }}" // SD card / USB volume
                    }
                    "com.android.providers.media.documents" -> {
                        val parts = id.split(":", limit = 2)
                        val base = when (parts[0]) {
                            "video" -> MediaStore.Video.Media.EXTERNAL_CONTENT_URI
                            "audio" -> MediaStore.Audio.Media.EXTERNAL_CONTENT_URI
                            "image" -> MediaStore.Images.Media.EXTERNAL_CONTENT_URI
                            else -> return null
                        }
                        return queryData(base, "_id=?", arrayOf(parts.getOrElse(1) { "" }))
                    }
                }
                return null
            }
            if (uri.scheme == "content" && uri.authority == MediaStore.AUTHORITY) return queryData(uri, null, null)
        } catch (_: Exception) {
        }
        return null
    }

    @Suppress("DEPRECATION")
    private fun queryData(uri: Uri, sel: String?, args: Array<String>?): String? =
        contentResolver.query(uri, arrayOf(MediaStore.MediaColumns.DATA), sel, args, null)?.use { c -> if (c.moveToFirst()) c.getString(0) else null }

    // ------------------------------------------------------------ MediaStore
    private fun publish(file: File, mime: String, folder: String): String {
        val audio = mime.startsWith("audio/")
        val image = mime.startsWith("image/")
        if (Build.VERSION.SDK_INT >= 29) {
            val collection = when {
                audio -> MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                image -> MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                else -> MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
            }
            val values = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, file.name)
                put(MediaStore.MediaColumns.MIME_TYPE, mime)
                put(MediaStore.MediaColumns.RELATIVE_PATH, (if (audio) Environment.DIRECTORY_MUSIC else if (image) Environment.DIRECTORY_PICTURES else Environment.DIRECTORY_MOVIES) + "/" + folder)
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
            val uri = contentResolver.insert(collection, values) ?: throw Exception("MediaStore refused the file")
            contentResolver.openOutputStream(uri)?.use { out -> FileInputStream(file).use { it.copyTo(out, 1 shl 20) } }
            values.clear()
            values.put(MediaStore.MediaColumns.IS_PENDING, 0)
            contentResolver.update(uri, values, null, null)
            return uri.toString()
        }
        @Suppress("DEPRECATION")
        val dir = File(Environment.getExternalStoragePublicDirectory(if (audio) Environment.DIRECTORY_MUSIC else Environment.DIRECTORY_MOVIES), folder).apply { mkdirs() }
        val out = File(dir, file.name)
        file.copyTo(out, overwrite = false)
        MediaScannerConnection.scanFile(this, arrayOf(out.path), arrayOf(mime), null)
        return out.path
    }
}
