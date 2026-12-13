# Sources KiCad

Ce dossier doit contenir le **projet KiCad complet** de la carte de contrôle, pour que n'importe quel membre puisse la modifier (PO-01).

À ajouter :
- `load_switch.kicad_pro`, `load_switch.kicad_sch`, `load_switch.kicad_pcb`
- les bibliothèques de symboles et d'empreintes propres au projet (ou un lien vers le dépôt commun de bibliothèques)
- les modèles 3D utilisés par l'aperçu, s'ils ne viennent pas des bibliothèques standard

À ne **pas** ajouter (déjà exclus par le `.gitignore`) : `*-backups/`, `*.kicad_prl`, `fp-info-cache`, `*.lck`.

Après chaque modification du PCB, régénérer et committer les exports dans `../schema`, `../pcb` et `../fabrication`, et mettre à jour l'historique des révisions dans le [README de la carte](../README.md).
