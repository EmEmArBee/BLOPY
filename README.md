# BLOPY (by DRAG0N)

Fork of **Blop by Obsimo** (OSR-Experiment/OSR-1, GPL-3.0-only) for the M-VAVE FM-1. Same sound engine, same aquarium, plus:

- **SEL is a shift key.** A short tap on SEL is still the CHORDS page. SEL + SAVE / ARP / SEQ / PLAY / REC give the old fun functions (bowl, light, pirouette, picture only, food).
- **Load readout.** SEL + HOME shows (and hides) a line on the screen: CPU (the audio load in % of the time a block has), PK (the
  worst block of the last second, in %), OV (blocks over 90 % since boot), XR (audio underruns since boot). Over 100 means a
  crackle. Useful to see what makes it crackle: watch PK and XR while you change sound, play, or run the arpeggiator.
- **Chord editor.** Hold REC and press a key: the editor opens for that key (HOME leaves it, REC alone goes to the next of its 3 pages, SAVE stores).
  Page A: ROOT, QUALITY (maj, min, sus2, sus4, dim, aug), 3RD on/off, 5TH on/off. Page B: EXTRA (7, maj7, 6, add9, 9, maj9, 6/9),
  INVERSION, OCTAVES (this key only / all octaves), PRESET (1-8). Page C: the preset name, letter by letter.
  Custom presets 1-8 are after the 38 grids on the SELECT encoder. A fresh preset starts as the grid that was playing.
  Changes not saved are dropped when you leave.
- **Arpeggiator.** ARP opens its page (again: the second page, again: back to main). Page 1: MODE (off, up, down, up-down,
  random, played = chord-tone order), RATE (1/4, 1/8, 1/16, 1/32), OCTAVES (1-4), GATE. Page 2: SWING, LATCH (the arpeggio
  goes on after the key). It follows the clock (MIDI clock from the computer too) and goes out on MIDI. With a RHYTHM the
  pattern is the mask: a rest is a rest, its velocities are the arpeggio's. STRUM does nothing while the arpeggio plays.
- **LAGOON (PLAY + REC together).** The music of [PaperLagoon](https://github.com/hacha/paperlagoon) by hacha (its worlds, its
  hidden state, its scales and memory), played by this engine's voices: your sound, your reverb and delay. PLAY + REC again
  leaves. Inside: REC touched goes to the next page (LAGOON, SEQ, ENV, LFO, CHORDS, WORLD), REC held takes a phrase you play
  in, HOME is the first page, PLAY rests the music or lets it go on, SELECT/PRESET still choose the sound, FX opens BLOPY's
  effects. The keys offer to the music and sound a chord (a note, when the sequencer has chords). The big name between
  keys is the root the music is on. Not yet: the music following the sequencer's chords, the pulse, the lagoon's own
  graphics.
- **PLAY / STOP** starts the last chord's rhythm or arpeggio again, or stops it.
- Fixed: the same key in two octaves could play exactly the same notes (F#, Bb...).
- **Chord sequencer (boxes).** SEQ opens its 3 pages (again: the next page, then back to main). The screen shows the boxes of the
  pattern, 4 to start with. Page 1: BOX (the cursor), LENGTH (1/16 .. 4 bars, a bar to start with), VOICING, BOXES (how many, 1 to
  16: one box is a drone). A key on the keyboard puts its chord in the box under the cursor; the same key again empties it (a
  box with no chord is silence). Page 2, for the box under the cursor: RHYTHM, STRUM, OCTAVE. Page 3: SLOT (1-4) and ACTION
  (load, save, reset the pattern), done with the SAVE button.
  - PLAY / STOP starts and stops it (on the 16th clock, so with the tempo and the MIDI clock); the arpeggiator works on its chords.
  - A pattern keeps the grid, key and richness it was made with, and takes them back when you load it.
  - The boxes are played by the engine itself (dsp/engine.c), so the changes of chord are in time.

---

# Blop (by Obsimo)

Firmware pour le synthé M-VAVE FM-1 : grilles d'accords jouables à un doigt, rythmes d'accords, kick et
sidechain, glide, reverb. Par Obsimo / OSR Records. Construit sur [fm1-base](https://github.com/charlesvestal/fm1-base)
et [felucca-bsp](https://github.com/hugelton/felucca-bsp).

État : **prototype, jamais testé sur un vrai FM-1.** Le code tourne dans le simulateur et dans le navigateur.

## Commandes

Une seule fonction par commande, sans touche shift.

| Commande | Fonction |
| --- | --- |
| Les 27 touches | Accords de la grille : même nom de note, même accord (Do5 = 8e accord). Blanches = sûrs, noires = épices. Sous le Do4 une octave plus bas, au-dessus du Do5 une octave plus haut |
| SELECT | Grille d'accords (38) |
| ALGORITHM | Rythme des accords (16). OFF : l'accord sonne tant que la touche est enfoncée. Avec un rythme, l'accord continue (latch) : retaper la même touche l'arrête |
| PRESET | Son (32, la famille s'affiche) |
| K1 / K2 / K3 / K4 | Les 4 réglages de la page en cours, toujours affichés en bas de l'écran. Page principale : cutoff, glide, longueur des notes, batterie (niveau ; 0 = pas de batterie) |
| FX | Page FX : delay, tremolo, chorus, reverb |
| SCL | Page ACCORDS : tonalité, voicing, richesse, strum |
| ENV | Page GROOVE : BPM, swing, densité (moins / plus de coups), sidechain on/off |
| LFO | Page BASSE : son (off, sub, rond, acid, reese, pluck, FM), niveau, motif (8), filtre |
| EDIT | Page DÉCOR : bestiole (8), forme des yeux (6), fond (8), accessoire (6) |
| GLO | Page BATTERIE : pattern (10, chacun avec son kit), kick, hi-hat, rim |
| (rappuyer sur une page) | Retour à la page principale |
| HOME | Retour à la page principale. Tenu : l'aide |
| SAVE | Recul : la bestiole dans son bocal, la musique entendue depuis l'extérieur |
| ARP / SEQ / PLAY / REC | La lampe / une pirouette / l'image seule, sans infos / nourrir |
| OCT- / OCT+ | Octave |
| HOME + REC (tenir 3 s) | Retour aux réglages du premier démarrage (compte à rebours ; lâcher avant = rien) |

Au premier démarrage : pas de batterie, pas d'effets, une légère reverb. Quand on monte la batterie, le pattern de départ est KICK ONLY. L'écran du firmware est en anglais. Le sidechain (ON par défaut) pompe sur les
kicks du pattern dès que la batterie est au-dessus de 0, même si le kick lui-même est à 0.

L'écran : une bestiole noire aux yeux lumineux, vue comme une photo d'écran en gros plan (grille de pixels, moiré).
Elle nage vers l'accord (gauche/droite = la touche, haut/bas = la hauteur, avec le glide), gonfle sur les coups du
rythme, se fait écraser par le sidechain, chaque kick envoie une onde. L'eau change de couleur avec les accords.
Cutoff = eau claire ou sombre, reverb = points lumineux, delay = échos. Elle dort quand rien ne joue.

Les réglages se sauvent tout seuls 4 secondes après le dernier changement, quand aucun accord ne joue.

## MIDI vers Ableton

Par le câble USB (le FM-1 n'a pas de sortie MIDI en jack). Les notes partent comme elles sonnent : les 4 notes de
l'accord et la basse, canal 1, avec le rythme, le strum, le latch et le glide (legato : les nouvelles notes partent
avant que les anciennes s'arrêtent, donc un synthé réglé en glide « legato » glisse de l'une à l'autre). La batterie
n'est pas envoyée.

## Synchro MIDI depuis Ableton

Blop suit l'horloge MIDI (MIDI clock) qui arrive par USB : le tempo d'Ableton remplace le BPM (la page GROOVE affiche
« 124 SYNC »), et les rythmes, la basse et la batterie se calent sur ses temps. Quand Ableton s'arrête ou n'envoie plus
d'horloge, Blop continue seul au dernier tempo. Dans Ableton : Préférences → Link/Tempo/MIDI, ligne de sortie de
« Blop FM-1 », cocher **Sync**.

## Fabriquer le firmware

Le plus simple : pousser ce dépôt sur GitHub. Le workflow `.github/workflows/build.yml` télécharge l'outil de
compilation de JieLi et le SDK AC79, lance les tests du simulateur, puis fabrique `build/blop.fwsc`. Le fichier se
récupère dans l'onglet Actions, rubrique « Artifacts ».

En local (Linux x86-64) :

    git clone --recursive <ce dépôt> && cd osr1
    python3 fm1-base/tools/build.py . --host            # simulateur
    build/host/blop_host tests/basic.txt build/host      # tests, captures d'écran, sons
    fm1-base/tools/get_toolchain.sh && fm1-base/bsp/tools/get_sdk.sh
    JIELI_TOOLCHAIN=~/.jieli/toolchain AC79_SDK=~/.jieli/ac79-sdk python3 fm1-base/tools/build.py .
    tools/build_web.sh                                   # version navigateur (Zig)

## Fichiers

- `app.c` : commandes, grilles, écran 240 x 240, réglages
- `dsp/engine.c` : moteur sonore (voix sub / FM / corde pincée, filtre, enveloppes, séquenceur, kick, sidechain,
  chorus, delay, reverb)
- `data.h` : sons, rythmes et grilles, générés depuis le prototype (`node tools/gen_data.mjs`)
- `prototype/` : le prototype navigateur d'origine

## Charge processeur

Firmware réel (`Blop.fwsc`) lancé dans l'émulateur de la puce [fm1-emu](https://github.com/joakimeriksson/fm1-emu)
(horloge émulée à 240 MHz) : **18 à 19 % du temps dans l'interruption audio**, accord tenu (son SIROP), kick et
sidechain compris. Le vrai FM-1 tourne vers 360 MHz. Il reste donc beaucoup de marge (reverb plus riche, plus de voix).
À confirmer sur la machine (`plat_cpu_pct`).

## Télécharger

La dernière version compilée est sur la page **Releases** du dépôt (`Blop.fwsc`, pas encore testée sur un vrai FM-1).

## Licence

OSR-1 est un logiciel libre sous **GPL-3.0-only** (voir `LICENSE`). Le code reste public, chacun peut l'étudier, le
modifier et le redistribuer sous la même licence. Il peut donc reprendre du code d'autres firmwares FM-1 sous GPL
(Felucca, Clipper...) ; chaque emprunt est crédité dans `CREDITS.md`.

Les fichiers de fm1-base et felucca-bsp restent sous MPL-2.0 (compatible avec la GPL).
Le paquet installable contient trois fichiers du SDK AC79 de JieLi (Apache-2.0).
