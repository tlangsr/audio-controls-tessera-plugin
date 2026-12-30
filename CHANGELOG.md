# Changelog

## 0.4.1
- The README and the hint in the editor say that a speaker must be in Music Assistant to be selected.

## 0.4.0
- The speaker lists in the editor show Music Assistant's speakers only, so the same Sonos from another integration is no
  longer picked by mistake.
- Speakers play in sync more reliably: one that is not in the group after a few seconds is asked again before it gets a
  stream of its own.
- A speaker that is not Music Assistant's, in a list with ones that are, says so under its name. Those two kinds cannot
  play in sync; before, they started apart without a word.
- When speakers could not join, the large key says how many are not in sync.

## 0.3.0
- A fourth key, Match volume, sets every speaker to the same volume: the average of what they have now.
- Hold a speaker to set the volume of that one alone, with a bar to drag and keys for the last few percent.
- Louder and softer reach every picked speaker, also when more than six are picked.

## 0.2.0
- With more than five speakers or stations the keys get smaller, two beside each other, so more fit on one page.
- All speakers plays on every speaker you added that is online. Before, it could leave out a Sonos that Music Assistant
  gives another kind of id, or one playing from a television.

## 0.1.0
- First version: pick a station and one, several or all of speakers, and play.
