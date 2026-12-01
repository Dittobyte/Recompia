// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

/** Why a change of players was refused (the PC launcher's error texts, profiles.rs / profile_store.rs). The screens show each one in
 *  the app's language (PlayersText); [arg] is the name or number the text names. */
class ProfileError(val kind: Kind, val arg: String = "", cause: Throwable? = null) : Exception("${kind.name} $arg", cause) {
    enum class Kind {
        NAME_EMPTY,        // "Type a name for the profile."
        NAME_TOO_LONG,     // at most MAX_NAME characters
        NAME_CONTROL,      // no control characters
        NAME_TAKEN,        // another player has that name (ASCII case ignored)
        NOT_FOUND,         // that profile does not exist
        FIRST_STAYS,       // the first player holds the existing save
        DAMAGED_KEPT,      // profiles.json is damaged and could not be copied aside: nothing changed
        BUSY,              // the game or a build is running
        UNREADABLE,        // pkp.ini or a player's file exists but could not be read: nothing is written over it
        WRITE,             // a file could not be written
    }
}
