# Audio Controls

Radio on the left, speakers on the right. Pick a station, pick one, several or all speakers, and press play. For Tessera
screens of 7 inches and more, with Home Assistant's Music Assistant integration.

> **Your speakers must be in Music Assistant.** Only speakers that Music Assistant knows can be selected in this plugin.
> If one is missing from the list, add it in Music Assistant first (**Settings**, then **Providers**; for Sonos, the Sonos
> provider), and check that it shows in Home Assistant under the **Music Assistant** integration.
> The editor's button to show all entities also lists speakers of other integrations: do not pick those, they cannot play
> in sync.

## Set up

1. In Home Assistant you need the integrations **Music Assistant** (with every speaker you want to use in it) and **Radio Browser**.
2. In Tessera, go to **Plugins**, **Add with a link**, paste the address of this repository, tick your screen and apply.
   The screen builds once.
3. In **Layout**, place the **Audio Controls** tile, best over a whole page (at least 3x3).
4. Under **Stations**, type part of a name and pick from the list, up to 12. Radio stations saved in your Music
   Assistant library show under them by themselves.
5. Under **Speaker 1** to **Speaker 8**, choose your speakers. The list shows only Music Assistant's players: a speaker
   that is not in Music Assistant is not there to select. Televisions it knows are among them, and so are the media
   players of your Tessera screens, whose ids look the same.

## On the screen

| Part | What it does |
|---|---|
| A station | Picks it. Nothing changes yet. |
| **All speakers** | Picks every speaker you added that is online, and plays the picked station there at once. Again: picks none (the music plays on). For a tile of only Sonos, add only your Sonos speakers. |
| A speaker | Adds it or takes it off. Hold it for half a second to set the volume of that speaker alone: drag the bar, or use − and + for 1 % at a time. Tap beside the popup to close it. |
| **Play on ...** | Plays the station on the picked speakers. |
| − and + | The volume of every picked speaker, 5 % at a time. |
| **Match volume** | Sets every speaker that is online, picked or not, to one volume: the average of what they have now. |
| Stop | Stops the picked speakers. One that plays along with speakers you did not pick leaves their group. |

## Good to know

- With more than five speakers, or more than five stations, that side changes to smaller keys, two beside each other,
  where the screen is wide enough for them. **All speakers** keeps the whole width at the top.
- **Playing in sync.** With **Play in sync** on, the picked speakers are grouped and play one stream. Every speaker must be
  Music Assistant's for that. Home Assistant often lists a Sonos twice, once from the Sonos integration and once from
  Music Assistant: one that says **Not Music Assistant** under its name is the wrong one of the two. Choose the other in
  the tile's settings.
- A speaker that does not join is asked again after eight seconds, and gets the station by itself after sixteen. It may
  run a moment behind then, and the large key says how many are not in sync.
- The station's name under a speaker is the one this screen started. When something else is started straight after it from
  another app, the old name can stay until the speaker stops.
- Home Assistant's answer with the saved stations has a size limit: about the first ten show.

## Privacy

What you type in the station search goes to the public [Radio Browser](https://www.radio-browser.info) directory
(`de1.api.radio-browser.info`), from the Tessera app. Everything else goes through your own Home Assistant.
