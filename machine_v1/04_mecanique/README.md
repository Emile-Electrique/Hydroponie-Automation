# V1 · 04 · Mécanique et hydraulique

| Sous-dossier | Contenu |
|---|---|
| [`cao/assemblage/`](cao/assemblage/) | Modèles 3D de la machine assemblée |
| [`cao/composants/`](cao/composants/) | Modèles 3D des composants achetés ou fabriqués (carte de contrôle, ESP32…) |
| [`boitier/`](boitier/README.md) | Plans du caisson, fichiers d'impression 3D des façades, quincaillerie |
| [`hydraulique/`](hydraulique/README.md) | Réservoir, tubulures, points d'injection, position des sondes |

## Le boîtier du prototype 1

<p align="center">
  <img src="../../10_journal/photos/2026/PXL_20260501_142236701.jpg" alt="Intérieur du boîtier du prototype 1" width="70%">
</p>

- **Caisson** : bois massif assemblé et teint, ouvert à l'avant et à l'arrière.
- **Façades** : panneaux imprimés en 3D (noirs), vissés sur le caisson. La façade avant porte l'afficheur du transmetteur de pH et la fenêtre de l'écran TFT.
- **Dessus** : les 4 pompes doseuses traversent le panneau supérieur ; les têtes de pompe et les tubes restent à l'extérieur, les moteurs à l'intérieur.
- **Intérieur** : rail DIN avec borniers de répartition, goulottes, relais statiques et bloc d'alimentation fixés au fond, carte de contrôle sur le côté gauche.
- **Ventilation** : ventilateur de 12 V sur la paroi droite.
- **Panneau arrière** : embase C14, prise de la pompe et sorties C7 pour l'éclairage.

## Modèles 3D

| Fichier | Contenu | Format |
|---|---|---|
| [`contraption_v2_v16.usdz`](cao/assemblage/contraption_v2_v16.usdz) | Assemblage daté du 2026-04-06, pendant la construction de la V1. Le « v2 » de son nom semble désigner une itération du modèle 3D, pas la machine V2 *(à confirmer)* | USDZ : s'ouvre directement sur iPhone, iPad ou Mac |
| [`assemblage_v4.usdz`](cao/assemblage/assemblage_v4.usdz) | Assemblage, version 4 | USDZ |
| [`assemblage_v5.glb`](cao/assemblage/assemblage_v5.glb) | Assemblage, version 5 | glTF binaire : visionneuse web ou Blender |
| [`carte_de_controle_3d.step`](cao/composants/carte_de_controle_3d.step) | Carte de contrôle avec ses composants | STEP (exporté de KiCad) |
| `esp32_30pin.*` | Module ESP32 DevKitC 30 broches | SolidWorks (`.SLDPRT`), Creo (`.prt`), Parasolid (`.x_t`), IGES |

**À ajouter** : les fichiers sources du logiciel de CAO de l'assemblage (préciser le logiciel), et un export STEP de l'assemblage complet pour que tout le monde puisse l'ouvrir.

## Pour reproduire le boîtier

La documentation nécessaire à une deuxième machine (plans de découpe du bois, fichiers STL des façades, liste de quincaillerie) est à rassembler dans [`boitier/`](boitier/README.md). La nouvelle structure, elle, se documente dans la [V2](../../machine_v2/04_mecanique/README.md).

## Évolutions envisagées
- Boîtier plastique ou métallique, plus facile à reproduire et à certifier (risque R-10).
- Séparation physique entre le compartiment secteur et le compartiment des fluides.
- Bac de rétention sous les têtes de pompe.
