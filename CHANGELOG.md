# Version history

## 0.9.6 - 2027-01-01
- The button hint pictures are the right size now, like the console's own: A, B, X and Y at 48x48, and the BACK and START pills to match. They were drawn too small and too big before.

## 0.9.5 - 2026-12-31
- On the sign-in screen, B now exits to the Dashboard.
- The BACK and START hints are now pictures of the buttons, like the console's own.

## 0.9.4 - 2026-12-31
- The program file now carries the PlexBOX name and logo, so dashboards can show them as its icon.

## 0.9.3 - 2026-12-31
- New A, B, X and Y button hints in the colours of the console's own, with the letter centred and a small shadow.
- The words beside the button hints now sit level with the middle of the buttons.

## 0.9.2 - 2026-12-30
- All text is now in Google Sans, with real bold weights. The thickened bold text of 0.9.1 is gone, and there is no wait on the first launch.

## 0.9.1 - 2026-12-30
- A new install (for example from Open Bay) now starts. The 0.9.0 download was missing the text fonts, so the app closed straight away.
- On its first launch the app now makes its text from the Segoe font already on your console. This takes a few seconds, once.

## 0.9.0 - 2026-12-28
- Music: your music libraries are in the side menu, with Recently Played, Recently Added, playlists, and pages for Artists, Albums, Playlists and Songs.
- Music keeps playing while you browse, with a small player along the bottom. START opens Now Playing from anywhere.
- Now Playing opens on a full screen visualiser with eight MilkDrop and Geiss style visualisations. Y, or the button at the bottom left, switches between it and the artwork with what is up next.
- LB and RB change the visualisation, LT and RT change the song.
- Hold A on a song, album, artist or playlist for Play next, Add to queue and more.
- Search also finds artists and albums.
- The side menu, and the menu in the video player, now open with the BACK button instead of X.
- FLAC music plays lossless, straight from the file, and MP3 files play as they are. Other formats (and a FLAC over 128 MB) are converted to MP3 by the server. 24-bit files play at 16 bits.

## 0.8.1 - 2026-12-24
- The app is now called just PlexBOX. Settings and sign-in are kept.
- Its files and folder are now named PlexBOX too.
- The PlexBOX logo is at the top of the side bar: the X when it is closed, the full name when the menu is open.
- The sign-in, profile and server screens show the logo too, and the app has a new dashboard icon.

## 0.8.0 - 2026-12-23
- A new look: Material colours, pill buttons, rounder posters and a flat bar along the bottom for the button hints.
- X opens the side menu, B is always Back or Close, A is always Select. Search no longer uses X for Delete (it has Delete and Clear keys).
- The side menu now opens by moving the small icons and names into the full menu instead of sliding a panel over them.
- On the home screen the rows slide up and down as whole rows, the row you leave fades out, and the row you are on slides sideways under a fixed highlight.
- Sounds when moving, choosing, going back, and typing on the search keyboard.
- The pop-up menus (the "..." menu, the player's menu) and Settings use the same pill shapes, and a short message appears as a snackbar at the bottom left.
- In the player X opens the menu (Play from start, Mark watched and close, Show stats) and Y picks subtitles.
- Text is Segoe UI, and the hints use the console's own A, B, X and Y button pictures.
- Holding A on a Continue Watching card opens a menu: Resume or Play, Play from start, Mark as watched or unwatched, Go to season, Go to show, Remove from continue watching.
- The pop-up menus (Continue Watching, the "..." menu, the player's menu) have a Material icon before each entry.
- The open side menu's entries are centred up and down.
- The interface sounds are stored as XMA, so the console's own hardware decodes them (tools/make_xma.ps1 makes them from the WAVs).
- On a show's page, LB and RB switch to the previous and next season, and the season buttons glide along instead of jumping.
- Sounds play the moment a button goes down, and every sound is loaded at start so none stalls the first time.

## 0.7.2 - 2026-12-23
- An episode page has a "..." menu after Mark watched / unwatched, with Go to show and Go to season.
- "Play from start" is always there next to Resume once an episode or film has been started. A watched one just says Play.

## 0.7.1 - 2026-12-23
- The whole video is saved to the console's hard drive as it plays, so jumping to another place starts at once from what is already there. It is deleted when you leave the player.
- Converted videos use a realistic bitrate (about three times the original's, at least 6 Mbit/s) instead of up to 30 Mbit/s, so they use far less network.
- Starting a video again soon after another (scrubbing, resuming) no longer fails with a 400 error: the app waits and asks the server again.
- The Plex dashboard now shows a converted video as converted, instead of as a separate direct-play stream.
- If the sound output ever stops in the middle of a video, the picture keeps going and the sound is restarted, instead of everything freezing for a minute or two.
- Fixed no sound on episodes whose sound is AAC (including 5.1), such as Curb Your Enthusiasm.
- "Popular in Your Libraries" is below the TV rows on Home.
- Video smaller than 1080p is scaled up to fill the screen (a wide film keeps its bars top and bottom).
- "Exit to Dashboard" at the bottom of the side menu. The menu hints show "A Select" and "B Close Menu".
- The loading spinner is 15% larger.
- The B "Menu" hint is gone. While the side menu is open, the button hints show only "B Close Menu", over the menu.
- The yellow selection outline now slowly pulses, fading to 40% and back every 4 seconds, and starting at full strength on each new item you move to.
- New, unwatched movies and shows have a yellow corner flag (following the rounded corner) instead of a dot (watched ones have no mark).
- Covers that load late no longer freeze the screen for a moment.

## 0.7.0 - 2026-12-23
- Text subtitles are drawn by the Xbox itself, so your video no longer has to be converted to show them.
- Turning text subtitles on, off or changing language no longer restarts the video.
- Picture subtitles (from discs) are still added by the server.

## 0.6.0 - 2026-12-23
- Picture and sound are both sent as they are when the Xbox can play them, so your server does less converting.
- AAC and AC-3 sound now play, including 5.1.
- Original video is also used at the 1080p and 720p settings when the file already fits.
- "Max" now allows up to 30 Mbps.
- Interlaced video and unusual H.264 types are converted rather than risked.

## 0.5.0 - 2026-12-22
- "Skip intro" button over a show's opening titles, where your server has marked them.
- "Up next" card near the end of an episode.
- Chapter marks on the seek bar, LT / RT to jump chapters, and seeking on the bar itself (Up from the buttons).
- H.264 files the Xbox can decode are passed through untouched; only the sound is converted.
- B first puts the player controls away, then leaves.

## 0.4.1 - 2026-12-22
- Y opens Search from anywhere but the player.
- Rows no longer slide under the side icons or the button hints.
- The search keyboard is laid out QWERTY.
- Home has one Continue Watching row, as Plex's own apps do, with On Deck folded into it.

## 0.4.0 - 2026-12-22
- Animations: screens, the side menu, player controls and menus slide and fade, and artwork fades in.
- Side menu icons on every screen but the player, and coloured A / B / X button hints bottom left.
- In the player the first press only shows the controls.
- Artwork is kept on the drive, so it appears at once next time.

## 0.3.1 - 2026-12-22
- Playback is smooth at native 1080p: every frame shown, decoded on the graphics chip.

## 0.3.0 - 2026-12-22
- First playback: hardware video decoding, sound, the player screen with quality, subtitles and on-screen stats. Not yet smooth.

## 0.2.0 - 2026-12-22
- Google Material icons on the side menu (shown closed and open) and on the Play and watched buttons.
- Loading uses the Xbox 360's own spinner.
- Fixed cast photos and a darker side menu.
- Movie and TV libraries with sorting, detail pages with cast, seasons and episodes, search, settings and a side menu.

## 0.1.0 - 2026-12-22
- The first real screens: sign in to plex.tv by code or email and password, choose a profile (with PIN), find your server, and a home screen with your rows and artwork. Built to the mock-up.

## 0.0.8 - 2026-12-22
- Secure connection to plex.tv from the console, with certificate checking.

## 0.0.7 - 2026-12-22
- Draws at 1080p, one-to-one with the screen; 1080p video picture decoded and shown.
- The app can be closed from the PC cleanly. Cutting it off with the decoder open had frozen the console.

## 0.0.6 - 2026-12-22
- Video test passed: the Xbox's graphics chip decoded an H.264 picture and drew it on screen.
- Licensed under GPL-3.0; the decoder code builds on HG-ERIK's project.

## 0.0.5 - 2026-12-22
- Rebuilt with Microsoft's Xbox 360 XDK. Same first screen, drawn on whole pixels.

## 0.0.4 - 2026-12-22
- First app for the console: shows the PlexBOX Legacy name and version, and Back exits. Run on the console: starts, shows its first screen and exits cleanly.

## 0.0.3 - 2026-12-22
- Named PlexBOX Legacy. Mock-up approved.

## 0.0.2 - 2026-12-22
- Mock-up player redone: round previous, play and next buttons in the centre, quality on the far left, closed captions and more options on the far right.

## 0.0.1 - 2026-12-22
- Project set up.
- First interactive mock-up of the whole interface: sign-in, profiles, servers, home, libraries, details, TV shows, search, settings and player.
