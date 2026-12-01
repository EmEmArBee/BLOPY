# Crédits

BLOPY par DRAG0N, fork de OSR-1 / BLOP par Obsimo (OSR Records), sous GPL-3.0-only.
Le code d'origine reste © Obsimo (OSR Records) ; les modifications de ce fork sont © DRAG0N.

## Construit sur

| Projet | Auteur | Licence | Utilisé pour |
| --- | --- | --- | --- |
| [fm1-base](https://github.com/charlesvestal/fm1-base) | Charles Vestal | MPL-2.0 | plateforme : écran, panneau, audio, MIDI, stockage, simulateur, outils de build ; `web/emu/worklet.js` |
| [felucca-bsp](https://github.com/hugelton/felucca-bsp) | Leo Kuroshita (Hügelton Instruments) et contributeurs | MPL-2.0 | couche matérielle, chargeur de mise à jour, empaquetage |
| SDK AC79 de JieLi | JieLi Technology | Apache-2.0 | trois fichiers dans chaque paquet `.fwsc` (récupérés au build, jamais copiés ici) |

## Code repris d'autres firmwares

Aucun pour l'instant. Chaque emprunt sera listé ici : projet, auteur, licence, fichiers concernés.

LAGOON (dsp/lagoon.c, dsp/lagoon.h, dsp/lg_parts.c): the music of PaperLagoon by hacha (GPL-3.0-only), with parts of AMB-1
by Charles Vestal (MPL-2.0, notice kept at the top of dsp/lg_parts.c). Its own voices, echo, plate and age are replaced here
by this engine's; what is kept is the generator (worlds, hidden state, scales, memory).
