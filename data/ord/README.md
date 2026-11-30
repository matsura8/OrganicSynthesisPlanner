# ORD reaction database

`ord_reactions.sqlite.tar.zst` (Git LFS, ~120 MB) unpacks to
`ord_reactions.sqlite` (484 MB, schema `osp-reaction-db-v1`): 1,142,381
distinct reactions and 91,062 functional-group transformations derived from
the Open Reaction Database snapshot `open-reaction-database/ord-data`
(Hugging Face revision 69a17d69...).

**License: CC BY-SA 4.0.** Data from the Open Reaction Database
(https://open-reaction-database.org), adapted by tools/ord/build_reaction_db.py
(deduplicated reactions, functional-group masks, transformation statistics).
Redistributions of this file or of files derived from it must keep this
attribution and use the same license. This license covers only the data;
the OSP source code is Apache-2.0.

Fetch it with `git lfs install && git lfs pull`. The build unpacks it and
`cmake --install` installs it to `share/osp/` (option `OSP_BUNDLE_REACTION_DB`).
See docs/REACTION-DB.md.

SHA-256:

    c78d2ccf70f2ec8d6e34ed2526a9a9b7be854e27429c5bfe32cbbaf663d78efb  ord_reactions.sqlite
    c4ba183ed1e7727913328e5a00d2ae4c33e73070590c9562277ff21f386f8f8f  ord_reactions.sqlite.tar.zst
