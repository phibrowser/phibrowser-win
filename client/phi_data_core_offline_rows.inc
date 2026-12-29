// Executed only on private scratch copies. A failed guard aborts the export.
R"sql(
PRAGMA trusted_schema=OFF;
PRAGMA synchronous=FULL;
BEGIN IMMEDIATE;
CREATE TEMP TABLE guard(ok INTEGER NOT NULL CHECK(ok=1));
-- The launch tree retains the snapshot's native directories. Require a
-- bijection for every data-bearing owner. Never match names, reuse a conflicting
-- folder or redirect a non-default owner to Default.
CREATE TEMP TABLE owners(src TEXT PRIMARY KEY NOT NULL, dst TEXT UNIQUE NOT NULL, native_guid TEXT NOT NULL);
INSERT INTO owners
 SELECT p.local_id,b.profileId,b.guid FROM core.profiles p JOIN main.profile b
 ON (p.guid=b.guid OR (
     length(CAST(p.guid AS BLOB))=36 AND length(CAST(b.guid AS BLOB))=36
     AND p.guid GLOB '????????-????-????-????-????????????'
     AND length(replace(p.guid,'-',''))=32
     AND replace(p.guid,'-','') NOT GLOB '*[^a-fA-F0-9]*'
     AND p.guid=b.guid COLLATE NOCASE))
 AND p.guid!='' AND (p.local_id='Default')=(b.profileId='Default');
INSERT INTO guard SELECT
 (SELECT count(*) FROM core.store_meta)=1
 AND NOT EXISTS(SELECT 1 FROM main.sqlite_master WHERE type IN ('trigger','view'))
 AND NOT EXISTS(SELECT 1 FROM core.sqlite_master WHERE type IN ('trigger','view'))
 AND NOT EXISTS(SELECT 1 FROM core.profiles WHERE availability!=0 OR scope!=0)
 -- Unmatched snapshot-only cache rows remain in place. A core-only
 -- cache row cannot supply a Chromium directory. Never infer ownership.
 AND NOT EXISTS(SELECT 1 FROM main.profile b WHERE NOT EXISTS(SELECT 1 FROM owners WHERE dst=b.profileId)
   AND (b.profileId='Default' OR b.bookmarkRootGuid IS NOT NULL OR b.syncId IS NOT NULL
     OR EXISTS(SELECT 1 FROM core.profiles p WHERE p.local_id=b.profileId COLLATE NOCASE OR p.guid=b.guid COLLATE NOCASE)
     OR EXISTS(SELECT 1 FROM main.space WHERE profileId=b.profileId)
     OR EXISTS(SELECT 1 FROM main.tab WHERE profileId=b.profileId)))
 AND NOT EXISTS(SELECT 1 FROM core.profiles p WHERE NOT EXISTS(SELECT 1 FROM owners WHERE src=p.local_id)
   AND (p.local_id='Default' OR p.sync_uuid IS NOT NULL OR p.display_name IS NOT NULL
     OR EXISTS(SELECT 1 FROM main.profile b WHERE b.profileId=p.local_id COLLATE NOCASE OR b.guid=p.guid COLLATE NOCASE)
     OR EXISTS(SELECT 1 FROM core.spaces WHERE profile_id=p.local_id)
     OR EXISTS(SELECT 1 FROM core.tab_rows WHERE profile_id=p.local_id OR (pin_owner_kind=1 AND pin_owner_id=p.local_id))
     OR EXISTS(SELECT 1 FROM core.bookmark_roots WHERE profile_id=p.local_id)
     OR EXISTS(SELECT 1 FROM core.profile_mappings WHERE local_id=p.local_id)
     OR EXISTS(SELECT 1 FROM core.profile_local_state WHERE local_id=p.local_id)))
 AND NOT EXISTS(SELECT 1 FROM main.profile GROUP BY lower(guid) HAVING count(*)>1)
 AND NOT EXISTS(SELECT 1 FROM main.profile GROUP BY lower(profileId) HAVING count(*)>1)
 AND NOT EXISTS(SELECT 1 FROM core.profiles GROUP BY lower(local_id) HAVING count(*)>1)
 AND NOT EXISTS(SELECT 1 FROM owners a JOIN owners b ON a.src=b.dst COLLATE NOCASE WHERE a.dst!=b.dst)
 AND NOT EXISTS(SELECT 1 FROM owners GROUP BY lower(dst) HAVING count(*)>1)
 AND NOT EXISTS(SELECT 1 FROM owners GROUP BY lower(src) HAVING count(*)>1)
 AND NOT EXISTS(SELECT 1 FROM core.profiles GROUP BY lower(guid) HAVING count(*)>1)
 -- Visibility 1 is a retained deletion shell. The legacy reader has
 -- no hidden flag. Publish only visible Spaces and retain shell history
 -- in the core. Reject dangling live references and unknown states.
 AND NOT EXISTS(SELECT 1 FROM core.spaces s WHERE s.visibility!=0 AND (
   s.visibility!=1 OR s.local_id='default-space'
   OR NOT EXISTS(SELECT 1 FROM core.spaces WHERE visibility=0)
   OR EXISTS(SELECT 1 FROM core.host_effects WHERE kind IN (5,6) AND stage=2
             AND target_identity=CAST(s.local_id AS BLOB))
   OR EXISTS(SELECT 1 FROM core.bookmark_roots WHERE space_ref_id=s.local_id)
   OR EXISTS(SELECT 1 FROM core.tab_rows WHERE space_id=s.local_id OR (pin_owner_kind=2 AND pin_owner_id=s.local_id))
   OR EXISTS(SELECT 1 FROM core.url_rules WHERE space_id=s.local_id AND deleted_at IS NULL)
   OR EXISTS(SELECT 1 FROM core.space_preferences WHERE space_id=s.local_id)
   OR EXISTS(SELECT 1 FROM core.space_local_state WHERE local_id=s.local_id)))
 AND NOT EXISTS(SELECT 1 FROM core.url_rules WHERE target_kind NOT IN (0,1,2,3)
   OR (target_kind=1 AND space_id IN ('__phi_kiosk__','space.incognito')))
 AND NOT EXISTS(SELECT 1 FROM core.tab_assets WHERE format NOT IN (0,1) OR pane NOT IN (0,1))
 AND NOT EXISTS(SELECT 1 FROM core.tab_rows WHERE row_kind NOT IN (1,2,3)
   OR (content_intent IS NOT NULL AND (row_kind!=3 OR
       phi_pin_edit(content_intent,title,url,content_stamp)!=1))
   OR (pin_dormant=1 AND (row_kind!=3 OR pin_owner_kind!=1
     OR (SELECT actual_pin_scope FROM core.data_settings)!=2
     OR EXISTS(SELECT 1 FROM core.spaces s WHERE s.profile_id=tab_rows.profile_id AND s.visibility=0)))
   OR (row_kind=3 AND (source_type!=1 OR (pin_dormant=0 AND pin_owner_kind!=(SELECT actual_pin_scope FROM core.data_settings))
     OR (pin_owner_kind=0 AND (profile_id IS NOT NULL OR space_ref_kind IS NOT NULL))
     OR (pin_owner_kind=1 AND (profile_id IS NOT pin_owner_id OR space_ref_kind IS NOT NULL))
     OR (pin_owner_kind=2 AND (profile_id IS NULL OR space_ref_kind IS NULL
       OR pin_owner_id IS NOT CASE WHEN space_ref_kind=0 THEN 'default-space' ELSE space_id END)))))
 AND (SELECT count(*) FROM core.data_settings WHERE actual_pin_scope=desired_pin_scope
   AND pending_scope_operation IS NULL AND actual_pin_scope IN (0,1,2))=1;
-- Windows stores a pair and up to two extra URL/title panes. Original member
-- identities and precise timestamps remain in the sealed current envelope.
INSERT INTO guard SELECT NOT EXISTS(
 SELECT 1 FROM core.tab_rows t LEFT JOIN core.tab_rows a ON a.local_id=t.split_anchor
 WHERE (t.split_slot IS NULL)!=(t.split_anchor IS NULL) OR
 (t.split_anchor IS NOT NULL AND (t.row_kind!=3 OR a.split_slot IS NOT 0
 OR a.split_anchor IS NOT t.split_anchor OR t.split_partner IS NOT NULL
 OR t.pin_owner_kind IS NOT a.pin_owner_kind OR t.pin_owner_id IS NOT a.pin_owner_id
 OR t.pin_dormant!=a.pin_dormant OR t.profile_id IS NOT a.profile_id OR t.local_index!=a.local_index+t.split_slot
 OR t.secondary_url IS NOT NULL OR t.pane3_url IS NOT NULL OR t.pane4_url IS NOT NULL
 OR (t.split_slot>=2 AND (t.override_title IS NOT NULL OR t.url='' OR
 EXISTS(SELECT 1 FROM core.tab_assets WHERE tab_id=t.local_id))))))
 AND NOT EXISTS(SELECT split_anchor FROM core.tab_rows WHERE split_anchor IS NOT NULL
 GROUP BY split_anchor HAVING count(*) NOT IN (3,4) OR min(split_slot)!=0
 OR count(DISTINCT split_slot)!=count(*) OR max(split_slot)!=count(*)-1);
DELETE FROM main.space_url_rule;
INSERT INTO main.space_url_rule(id,spaceId,host,pathPrefix,askBeforeRouting,sortOrder,createdDate,
 syncId,contentUpdatedDate,targetUpdatedDate,deletedDate,pendingLocalEdit,mergePartnerSyncId)
 SELECT local_id,CASE target_kind WHEN 0 THEN 'default-space' WHEN 1 THEN space_id
 WHEN 2 THEN '__phi_kiosk__' WHEN 3 THEN 'space.incognito' END,
 host,path_prefix,ask,sort_order,phi_ms(created_at,1),CAST(sync_uuid AS TEXT),
 phi_ms(content_edited_at,1),phi_ms(target_edited_at,1),phi_ms(deleted_at,1),
 pending_local_edit,CAST(merge_partner_uuid AS TEXT) FROM core.url_rules;
DELETE FROM main.tab;
DELETE FROM main.space;
DELETE FROM main.profile WHERE profileId IN (SELECT dst FROM owners);
DELETE FROM main.browser_data_settings;
INSERT INTO main.browser_data_settings(id,pinnedTabScopeRawValue)
 SELECT 'browser-data-settings',CASE actual_pin_scope WHEN 0 THEN 'app' WHEN 1 THEN 'profile' ELSE 'space' END FROM core.data_settings;
INSERT INTO main.profile(profileId,guid,displayName,bookmarkRootGuid,syncId,createdDate)
 SELECT (SELECT dst FROM owners WHERE src=local_id),(SELECT native_guid FROM owners WHERE src=local_id),display_name,root_id,CAST(sync_uuid AS TEXT),phi_ms(created_at,0)
 FROM core.profiles LEFT JOIN core.bookmark_roots ON profile_id=local_id AND space_ref_kind=0 WHERE local_id IN (SELECT src FROM owners);
INSERT INTO main.space(spaceId,profileId,name,colorHex,iconName,sortOrder,createdDate,updatedDate,bookmarkRootGuid)
 SELECT s.local_id,(SELECT dst FROM owners WHERE src=s.profile_id),s.name,s.color_hex,s.icon_name,s.sort_order,phi_ms(s.created_at,0),phi_ms(s.updated_at,0),b.root_id
 FROM core.spaces s LEFT JOIN core.bookmark_roots b ON b.space_ref_id=s.local_id AND b.space_ref_kind=1 AND b.profile_id=s.profile_id WHERE s.visibility=0;
INSERT INTO main.tab(guid,type,title,idx,url,favicon,faviconWidth,faviconHeight,createdDate,updatedDate,
 overrideTitle,isOpenned,isCreatedByChromium,needUpdateMetaData,spaceId,profileId,source,secondaryUrl,
 secondaryTitle,secondaryFavicon,secondaryFaviconWidth,secondaryFaviconHeight,splitPartnerGuid,
 splitExtraPanes,layout,lastSeen,icon,pinLineageId,isPinnedTabDormant,syncId,contentUpdatedDate,locationUpdatedDate,parentGuid)
 SELECT t.local_id,t.source_type,t.title,t.local_index,t.url,f.bytes,coalesce(f.width,0),coalesce(f.height,0),
 phi_ms(t.created_at,1),phi_ms(t.updated_at,1),t.override_title,t.is_opened,t.created_by_chromium,t.needs_metadata,
 CASE t.space_ref_kind WHEN 0 THEN 'default-space' ELSE t.space_id END,(SELECT dst FROM owners WHERE src=t.profile_id),t.source,t.secondary_url,t.secondary_title,
 g.bytes,coalesce(g.width,0),coalesce(g.height,0),
 CASE t.split_slot WHEN 0 THEN (SELECT local_id FROM core.tab_rows WHERE split_anchor=t.local_id AND split_slot=1)
 WHEN 1 THEN t.split_anchor ELSE t.split_partner END,
 CASE WHEN t.split_slot=0 THEN (SELECT json_group_array(json_object('url',url,'title',title))
 FROM (SELECT url,title FROM core.tab_rows WHERE split_anchor=t.local_id AND split_slot>=2 ORDER BY split_slot))
 WHEN t.pane4_url IS NOT NULL THEN json_array(json_object('url',t.pane3_url,'title',t.pane3_title),json_object('url',t.pane4_url,'title',t.pane4_title))
 WHEN t.pane3_url IS NOT NULL THEN json_array(json_object('url',t.pane3_url,'title',t.pane3_title)) END,
 t.layout,phi_ms(t.last_seen,1),t.icon,CAST(t.pin_lineage AS TEXT),t.pin_dormant,CAST(t.sync_uuid AS TEXT),
 phi_ms(t.content_edited_at,1),phi_ms(t.location_edited_at,1),t.parent_id
 FROM core.tab_rows t LEFT JOIN temp.icons f ON f.tab_id=t.local_id AND f.pane=0
 LEFT JOIN temp.icons g ON g.tab_id=t.local_id AND g.pane=1
 WHERE t.split_slot IS NULL OR t.split_slot<2;
INSERT INTO guard SELECT NOT EXISTS(SELECT 1 FROM main.tab t WHERE
 (parentGuid IS NOT NULL AND NOT EXISTS(SELECT 1 FROM main.tab p WHERE p.guid=t.parentGuid AND p.type=3))
 OR (splitPartnerGuid IS NOT NULL AND NOT EXISTS(SELECT 1 FROM main.tab p WHERE p.guid=t.splitPartnerGuid AND p.splitPartnerGuid=t.guid AND p.profileId IS t.profileId AND p.spaceId IS t.spaceId AND p.isPinnedTabDormant=t.isPinnedTabDormant))
 OR (spaceId IS NOT NULL AND spaceId!='default-space' AND NOT EXISTS(SELECT 1 FROM main.space s WHERE s.spaceId=t.spaceId AND s.profileId=t.profileId)));
COMMIT;
)sql"
