// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.recompia.pkp.ui.Ini
import java.io.File
import java.nio.file.Files

/**
 * Installs as players have them before the profiles rework, taken through what this app does with them (the settings page reading
 * them, the start of a game, adding and switching players), the PC launcher's migration_tests.rs cases: nothing is lost, and an older
 * launcher or runtime still reads the same values from the files it knows (copy, never move).
 */
class MigrationTest {
    private val scopes = File(System.getProperty("recompia.repo")!!, "runtime/docs").let {
        PlayerScopes(File(it, "controls_schema.json").readText(), File(it, "pkp_ini_schema.json").readText())
    }

    private val uidMisty = "00112233445566778899aabbccddeeff"
    private val netMisty = "aaaabbbbccccddddeeeeffff00001111"
    private val coopUid = "1234567890abcdef1234567890abcdef"
    private val misty = "p00112233"
    /** The player's values of the installs' pkp.ini: an extra switched off (camera_aim), camera keys; render_override is the PC's. */
    private val playerKeys = listOf("camera_aim" to "0", "camera_shoulder_side" to "0.5", "mouse_camera" to "0")
    private val pointers = setOf("play.player_controls", "play.player_ini")

    private fun pkpText(account: String, netUid: String) =
        "[fs]\nexefs = dump/exefs\nromfs = dump/romfs\nsave_dir = save\n\n[net]\nmode = auto\ninternet = false\n$netUid\n$account\n" +
            "[pkp]\ncamera_aim = 0\ncamera_shoulder_side = 0.5\nmouse_camera = 0\nrender_override = 0\n"

    private val controls = "# Recompia, play mode: controls and display.\n\n[meta]\ndefaults_rev = 7\n\n[mouse]\nyaw = 0.0021\ninvert_y = 1\n\n" +
        "[pad]\ndeadzone = 0.2\ncontroller = 2\n\n[display]\nvsync = 1\n\n[tweaks]\nlanguage = French\n\n" +
        "[bindings.play]\nMouse1 = btn_zr\nW = stick_l_up\n; = btn_x\n"

    /** A game folder as an install has it: pkp.ini, controls.ini, the first player's save and the Link Play uid. */
    private fun install(pkp: String): File {
        val d = Files.createTempDirectory("pkp-migration").toFile()
        File(d, "pkp.ini").writeText(pkp)
        File(d, "controls.ini").writeText(controls)
        val account = PlayerSaves.folder(File(d, "save"), PlayerSaves.accountKeyOf("")).apply { mkdirs() }
        File(account, "progress.bin").writeText("the first player's save")
        File(d, "save/coop-uid.txt").writeText(coopUid)
        return d
    }

    /** The version 1 list of the PC launcher 0.8.0 to 0.21.0: Ash (the existing save) and Misty, who is active. */
    private fun installV1(): File {
        val d = install(pkpText("[account]\nuid = $uidMisty\nnickname = Misty\n", "uid = $netMisty"))
        File(d, "profiles.json").writeText("{\"active\":\"$misty\",\"profiles\":[" +
            "{\"id\":\"default\",\"name\":\"Ash\",\"uid\":\"\",\"nickname\":\"Ash\",\"net_uid\":\"\"}," +
            "{\"id\":\"$misty\",\"name\":\"Misty\",\"uid\":\"$uidMisty\",\"nickname\":\"Misty\",\"net_uid\":\"$netMisty\"}]}")
        return d
    }

    /** Every file under [d] with its bytes. */
    private fun snapshot(d: File): Map<String, String> =
        d.walkTopDown().filter { it.isFile }.associate { it.relativeTo(d).invariantSeparatorsPath to it.readBytes().joinToString(",") }

    /** What the app does from its start to a game's start: the settings page reads the files, Play names the active player. */
    private fun start(d: File) {
        PlayerFiles.effectivePkp(d, scopes)
        PlayerFiles.effectiveControls(d, scopes)
        PlayerChanges.beforePlay(d, scopes)
    }

    private fun ini(f: File) = Ini.load(f)
    private fun values(f: File, skip: Set<String> = emptySet()) = ini(f).all().filter { it.first !in skip }.toMap()

    @Test fun a_without_profiles_nothing_is_written() {
        val d = install(pkpText("", ""))
        val before = snapshot(d)
        start(d)
        assertEquals(values(File(d, "pkp.ini")), PlayerFiles.effectivePkp(d, scopes)!!.all().toMap())
        assertEquals(controls, PlayerFiles.effectiveControls(d, scopes)!!.text())
        assertEquals("every file byte for byte", before, snapshot(d))
        assertFalse(File(d, "profiles").exists() || File(d, "profiles.json").exists())
        assertEquals(null, PlayerSaves.activeKey(d))
    }

    @Test fun b_a_version_1_list_upgrades_without_losing_anything() {
        val d = installV1()
        val pkpBefore = values(File(d, "pkp.ini"))
        val savesBefore = snapshot(File(d, "save"))
        start(d)

        // the first profile has copies of the player keys and the controls
        val first = ini(File(d, "profiles/default/player.ini"))
        for ((k, v) in playerKeys) assertEquals(k, v, first.get("pkp", k))
        assertNull("a PC key stays only in pkp.ini", first.get("pkp", "render_override"))
        val mine = ini(File(d, "profiles/default/controls.ini"))
        assertEquals("0.0021", mine.get("mouse", "yaw"))
        assertEquals("btn_zr", mine.get("bindings.play", "Mouse1"))
        assertNull(mine.get("display", "vsync"))

        // Misty, who shared the same files, reads the same values through hers, as the game will
        val now = PlayerFiles.effectivePkp(d, scopes)!!
        for ((k, v) in playerKeys) assertEquals(k, v, now.get("pkp", k))
        assertEquals("0", now.get("pkp", "render_override"))
        val c = PlayerFiles.effectiveControls(d, scopes)!!
        assertEquals("0.0021", c.get("mouse", "yaw"))
        assertEquals("stick_l_up", c.get("bindings.play", "W"))

        // the shared files: an older runtime reads every value it read before
        assertEquals("controls.ini byte for byte", controls, File(d, "controls.ini").readText())
        assertEquals("pkp.ini: only the names of Misty's files are new", pkpBefore, values(File(d, "pkp.ini"), pointers))
        assertEquals("profiles/$misty/player.ini", ini(File(d, "pkp.ini")).get("play", "player_ini"))

        // saves untouched; an older launcher still reads both profiles from the version 1 fields
        assertEquals(savesBefore, snapshot(File(d, "save")))
        val old = JSONObject(File(d, "profiles.json").readText())
        assertEquals(misty, old.getString("active"))
        val list = old.getJSONArray("profiles")
        assertEquals(listOf("default" to "", misty to uidMisty), (0 until list.length()).map { list.getJSONObject(it).let { p -> p.getString("id") to p.getString("uid") } })
        assertEquals(netMisty, list.getJSONObject(1).getString("net_uid"))

        // the first profile keeps its own extra switched off, and the active save folder follows the player
        assertEquals(PlayerSaves.uidKey(uidMisty), PlayerSaves.activeKey(d))
        PlayerChanges.select(d, scopes, "default")
        assertEquals("0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
        assertEquals("default", JSONObject(File(d, "profiles.json").readText()).getString("active"))
        assertEquals(PlayerSaves.accountKeyOf(""), PlayerSaves.activeKey(d))
    }

    @Test fun c_the_first_player_keeps_an_extra_off_and_a_new_player_reads_it_on() {
        val d = install(pkpText("", ""))
        val jake = PlayerChanges.add(d, scopes, "Jake").profiles[1].id
        assertEquals("the first player: still off", "0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
        PlayerChanges.select(d, scopes, jake)
        val theirs = PlayerFiles.effectivePkp(d, scopes)!!
        assertNull("a new player: the table's default, on", theirs.get("pkp", "camera_aim"))
        assertNull(theirs.get("pkp", "mouse_camera"))
        assertEquals("the PC's keys are everyone's", "0", theirs.get("pkp", "render_override"))
        assertEquals("the controls of the player who added them", "0.0021", PlayerFiles.effectiveControls(d, scopes)!!.get("mouse", "yaw"))
        assertEquals("pkp.ini keeps it for an older release", "0", ini(File(d, "pkp.ini")).get("pkp", "camera_aim"))
        PlayerChanges.select(d, scopes, "default")
        assertEquals("0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
    }

    @Test fun d_running_the_migration_again_changes_nothing() {
        val d = installV1()
        start(d)
        val once = snapshot(d)
        repeat(2) {
            ProfileStore.load(d)
            start(d)
        }
        assertEquals(once, snapshot(d))
    }

    @Test fun e_no_controls_ini_yet() {
        val d = installV1()
        File(d, "controls.ini").delete()
        start(d)
        assertFalse("controls.ini is never made by the app", File(d, "controls.ini").exists())
        for (id in listOf("default", misty)) {
            assertFalse("the game makes $id's controls at its start", File(d, "profiles/$id/controls.ini").exists())
            assertEquals("0", ini(File(d, "profiles/$id/player.ini")).get("pkp", "camera_aim"))
        }
    }

    // ---- the save screens ---------------------------------------------------------------------------------------------------------

    @Test fun account_folders_are_named_as_the_runtime_names_them() {
        assertEquals("010000000000000070636552484e4341", PlayerSaves.accountKeyOf(""))
        assertEquals(PlayerSaves.accountKeyOf(""), PlayerSaves.accountKeyOf("not a uid"))
        assertEquals("7766554433221100ffeeddccbbaa9988", PlayerSaves.accountKeyOf(uidMisty))
        val meta = PlayerSaves.metaText("7766554433221100ffeeddccbbaa9988")
        assertEquals("size=67108864\njournal=67108864\nowner=400a3a01ee4c000\nattr=00c0e41ea0a30004" + "7766554433221100ffeeddccbbaa9988" +
            "0000000000000000" + "01" + "00".repeat(31) + "\n", meta)
    }

    private fun saveIn(dir: File, text: String) {
        for (part in listOf("G00", "S00")) File(dir, part).mkdirs()
        File(dir, "G00/CMNDAT.BIN").writeText(text)
        File(dir, "S00/SYDAT.BIN").writeText(text)
    }

    @Test fun the_save_screens_touch_only_the_active_players_save() {
        val d = installV1()
        start(d)
        val save = File(d, "save")
        val mistyKey = PlayerSaves.activeKey(d)!!
        val ashKey = PlayerSaves.accountKeyOf("")
        saveIn(PlayerSaves.folder(save, mistyKey), "misty before")
        File(save, "account/$mistyKey.meta").writeText("meta of misty")
        File(save, "account/$mistyKey.work.123").mkdirs()
        val ashBefore = snapshot(PlayerSaves.folder(save, ashKey))

        // export: Misty's folder and .meta only, in the save folder's layout
        val names = PlayerSaves.exportFiles(save, mistyKey).map { it.first }.toSet()
        assertEquals(setOf("save/account/$mistyKey/G00/CMNDAT.BIN", "save/account/$mistyKey/S00/SYDAT.BIN", "save/account/$mistyKey.meta"), names)

        // import: a zip holding one account folder, whoever's it was, replaces Misty's; her old one goes to the backup
        val zip = Files.createTempDirectory("unpacked").toFile()
        saveIn(File(zip, "account/0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f"), "imported")
        val src = PlayerSaves.sourceIn(zip, mistyKey)!!
        val backup = File(d, "save-backup-x")
        assertTrue(PlayerSaves.importInto(save, mistyKey, src, backup, "x"))
        assertEquals("imported", File(PlayerSaves.folder(save, mistyKey), "G00/CMNDAT.BIN").readText())
        assertEquals("misty before", File(backup, "account/$mistyKey/G00/CMNDAT.BIN").readText())
        assertTrue(File(backup, "account/$mistyKey.work.123").isDirectory)
        assertEquals("meta of misty", File(backup, "account/$mistyKey.meta").readText())
        assertEquals("an existing .meta is kept", "meta of misty", File(save, "account/$mistyKey.meta").readText())
        assertEquals("the other player's save is not touched", ashBefore, snapshot(PlayerSaves.folder(save, ashKey)))
        assertFalse(File(save, "account").list()!!.any { it.contains(".import-") })

        // a zip with several players' saves and none of them Misty's is refused; one with hers picks hers
        assertFalse("the import moved the unpacked parts", File(src, "G00").exists())
        saveIn(File(zip, "account/0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f"), "again")
        saveIn(File(zip, "account/1e1e1e1e1e1e1e1e1e1e1e1e1e1e1e1e"), "other")
        assertNull(PlayerSaves.sourceIn(zip, mistyKey))
        saveIn(File(zip, "account/$mistyKey"), "hers")
        assertEquals(File(zip, "account/$mistyKey"), PlayerSaves.sourceIn(zip, mistyKey))

        // delete: Misty's folder, .meta and leftovers; Ash's save and the Link Play uid stay
        PlayerSaves.delete(save, mistyKey)
        assertFalse(PlayerSaves.folder(save, mistyKey).exists() || File(save, "account/$mistyKey.meta").exists())
        assertEquals(ashBefore, snapshot(PlayerSaves.folder(save, ashKey)))
        assertTrue(File(save, "coop-uid.txt").isFile)
    }

    @Test fun an_import_without_a_save_there_writes_its_meta() {
        val save = Files.createTempDirectory("pkp-save").toFile()
        val src = Files.createTempDirectory("unpacked").toFile().also { saveIn(it, "new") }
        val key = PlayerSaves.accountKeyOf(uidMisty)
        assertFalse(PlayerSaves.importInto(save, key, src, File(save.parentFile, "unused-backup-${save.name}"), "y"))
        assertEquals(PlayerSaves.metaText(key), File(save, "account/$key.meta").readText())
        assertEquals("new", File(PlayerSaves.folder(save, key), "S00/SYDAT.BIN").readText())
    }
}
