-- vim: ts=3
BEGIN TRANSACTION;
PRAGMA auto_vacuum=1;
PRAGMA cache_size=250;
PRAGMA default_cache_size=250;

-- The QDB information for this database
CREATE TABLE _qdb_info_ (
   version INTEGER NOT NULL
);
INSERT INTO _qdb_info_(version) VALUES(1001);


-- *******************************************************************************
-- *******************************************************************************
--                       @table CONTROLCONTEXTS
--   
--  The <fname>controlcontexts</fname> table defines MME control contexts. Control 
--  contexts define where clients can connect to the MME and control it.
--  Each control context can play one media track at a time, manage its own list of
--  items to play, and output playback to one zone.
--
--  Control contexts are statically configured and enumerated at startup time.
--
--  @field ccid The control context ID.
--  @field trksessionid The ID of the tracksession that is being used on the control
--					    context.
--  @field zoneid The ID of the zone to which the control context is outputting 
--				  playback.
--  @field rendid The ID of the renderer that this control context should use. 
--  @field name The name of the control context. This name will appear 
--  			as /dev/mme/<var>name</var>
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE controlcontexts (
	 	ccid            INTEGER PRIMARY KEY AUTOINCREMENT,
	 	trksessionid    INTEGER DEFAULT 0 NOT NULL REFERENCES trksessions,
	 	zoneid          INTEGER DEFAULT 0 NOT NULL REFERENCES zones,
	 	rendid          INTEGER NOT NULL REFERENCES renderers,
	 	name            TEXT NOT NULL UNIQUE
);

-- *******************************************************************************
-- *******************************************************************************
--                       @table RENDERERS
--   
--  The <fname>renderers</fname> table defines the <fname>io-media</fname> instances
--  that exist in the system, and the capabilities of these <fname>io-media</fname>
--  instances.
--  A control context uses the specified <fname>io-media</fname> to decoding and
--  encode work.
--
--  @field rendid    The ID of the renderer instance.
--  @field available The renderer availability. Set to 1 if this renderer can be
--					 used, 0 if it can't be used.
--  @field permanent Permanent renderers may not be removed.
--  @field path      The path to the renderer. For example: 
--					 <fname>/net/</fname><var>node</var><fname>/dev/io-media</fname>.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE renderers (
	 	rendid          INTEGER PRIMARY KEY AUTOINCREMENT,
	 	available       INTEGER DEFAULT 1 NOT NULL,
	 	permanent       INTEGER DEFAULT 1 NOT NULL,
	 	path            TEXT NOT NULL
);

-- *******************************************************************************
-- *******************************************************************************
--                       @table ZONES
--   
-- The <fname>zones</fname> table defines the MME zones. The output devices 
-- associated with a zone are listed in the <fname>zoneoutputs</fname> table.
--
--  @field zoneid The ID of the zone
--  @field name The name of the zone
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE zones (
      zoneid          INTEGER PRIMARY KEY AUTOINCREMENT,
      name            TEXT NOT NULL UNIQUE
);

-- *******************************************************************************
-- *******************************************************************************
--                       @table ZONEOUTPUTS
--   
-- The <fname>zoneoutputs</fname> table lists the output devices that are associated
-- with each zone. Each <var>zoneid</var> can have multiple rows to support multiple
-- output devices.
--
--  @field zoneid The ID of the zone.
--  @field outputdeviceid The IDs of the output devices in the zone.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE zoneoutputs (
	 	zoneid          INTEGER NOT NULL REFERENCES zones,
	 	outputdeviceid  INTEGER NOT NULL REFERENCES outputdevices
);

-- *******************************************************************************
-- *******************************************************************************
--                       @table OUTPUTDEVICES
--   
-- The <fname>outputdevices</fname> table lists known output devices. Output 
-- devices define where media can be sent.  An output device could be a GF layer, an 
-- <fname>io-audio</fname> PCM name, a Bluetooth headset, etc.
--
--  @field outputdeviceid The ID of the output device.
--  @field type The type of device, as defined by the enumerated type
--  <dtype>mme_outputtype_t</dtype> values: <const>OUTPUTTYPE_*</const>.
--  @field available The availability of the output device. Set to 1 for available.
--  @field permanent The device permanency. Set to 1 to make the device permanent 
--					 and forbid its removal.
--  @field name The name of the device.  This name can be shared with end users.
--  @field devicepath The location of the output device, used to connect to the 
--  output device. This path is not shared with end users.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE outputdevices (
	 	outputdeviceid  INTEGER PRIMARY KEY AUTOINCREMENT,
	 	type            INTEGER DEFAULT 0 NOT NULL,
	 	available       INTEGER DEFAULT 1 NOT NULL,
		permanent       INTEGER NOT NULL,
	 	name            TEXT NOT NULL UNIQUE,
	 	devicepath      TEXT NOT NULL UNIQUE
);


-- *******************************************************************************
-- *******************************************************************************
--                       @table SLOTS
--  The <fname>slots</fname> table lists the slots known to the MME. Slots define the 
--  physical locations where the MME looks for new mediastores.  The default setup
--  assumes two USB mass storage devices, one CD/DVD drive, and the hard drive.
--  You may wish to customize where the location of the hard drive. In addition, if 
--  you add control contexts and they have their own slots, you must add them to 
--  this table. Note that the local control context's hard drive must be the first 
--  entry in the table, with <var>msid</var> = 1.
--  
--  @field slotid           The ID for the slot.
--  @field active           Indicates whether the slot is active (available), or
--							unavailable:
--                          	* 1 = active
--  @field msid            	The ID of the mediastore associated with this slot.
--  @field slottype        	The type of slot.  These correspond to the 
--	<const>MME_SLOTTYPE_*</const> types defined in <fname sh>mme/interface.h</fname>:
--								* 0 = standard
--								* 1 = USB
--								* 2 = CD/DVD 
--								* 3 = harddrive
--								* 4 = media file system (<cmd>io-fs</cmd>)
--  @field zoneid           The ID of the zone associated with this slot.
--  @field max_lib_entries  The maximum number of library table entries an
--                          active media store in this slot is permitted to use.
--                          A value of 0 means there is no limit enforced.
--  @delete_at_start        If non-zero, mediastores that were listed as active
--                          at shutdown in this slot are deleted instead of
--                          being set to unvavailable.
--  @field path             The filesystem path to this slot.
--  @field name             The slot name. This name is used as the default for mediastores 
--                          without names.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE slots (
      slotid           INTEGER PRIMARY KEY AUTOINCREMENT,
      active           INTEGER DEFAULT 0 NOT NULL,
      msid             INTEGER DEFAULT 0 NOT NULL REFERENCES mediastores,
      multimsid        INTEGER DEFAULT 0 NOT NULL,
      slottype         INTEGER DEFAULT 0 NOT NULL,
      zoneid           INTEGER NOT NULL REFERENCES zones,      
      max_lib_entries  INTEGER DEFAULT 26000 NOT NULL,
      delete_at_start  INTEGER DEFAULT 0 NOT NULL,
      path             TEXT NOT NULL,
      name             TEXT DEFAULT NULL
      );
CREATE INDEX slots_msid_index ON slots(msid); -- important for trkcache query


-- *******************************************************************************
-- *******************************************************************************
--                       @table LANGUAGES
--
--  The <fname>languages</fname> table defines strings that your application can 
--  use for multi-language support.
--
-- @field language_id          The language ID.
-- @field active               Indicates whether this is the active (current)
--							   language.
--                          	* 1 = active
-- @field lang_code            The 2-character ISO639-1 language code.
-- @field language             The language name.
-- @field unknown              String for "unknown".
-- @field unknown_artist       String for "unknown artist"
-- @field unknown_album        String for "unknown album"
-- @field unknown_genre        String for "unknown genre"
-- @field unknown_category     String for "unknown category"
-- @field unknown_composer     String for "unknown composer"
-- @field synchronizing        String for "synchronizing"
-- @field unknown_track        String for building unknown title of CDDA and DVD-Audio tracks
-- @field unknown_chapter      String for building unknown title of DVD-Video tracks
-- @field unknown_title        String for building unknown title of DVD-Video tracks
-- @field unknown_group        String for building unknown title of DVD-Audio tracks
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE languages (
      language_id          INTEGER PRIMARY KEY AUTOINCREMENT,
      active               INTEGER DEFAULT 0 NOT NULL,
      lang_code	         TEXT NOT NULL,
      language             TEXT NOT NULL,
      unknown              TEXT,
      unknown_artist       TEXT,
      unknown_album        TEXT,
      unknown_genre        TEXT,
      unknown_category     TEXT,
      unknown_composer     TEXT,
      synchronizing        TEXT,
      unknown_language     TEXT,
      unknown_conductor    TEXT,
      unknown_soloist      TEXT,
      unknown_ensemble     TEXT,
      unknown_opus         TEXT,
      unknown_track        TEXT DEFAULT NULL,
      unknown_chapter      TEXT DEFAULT NULL,
      unknown_title        TEXT DEFAULT NULL,
      unknown_group        TEXT DEFAULT NULL
      );
      
-- *******************************************************************************
-- *******************************************************************************
--                      @table MediaStores
--  The <fname>mediastores</fname> table lists the mediastores known to the MME.
--  A mediastore is a collection of media tracks and/or files that the MME can
--  access and play.  Where a slot is the physical location of some media
-- (for example, a CDROM drive), a mediastore represents the media itself 
-- (for example, a CD).
--  <p>
--  Mediastores are managed by the MME, so you don't need to customize this table.
--
--  @field msid           The mediastore ID.
--  @field slotid         The ID of the physical slot associated with this mediastore.
--  @field available      Indicates whether the mediastore is available:
--						  	* 0 = not available, 
--						  	* 1 = available
--  @field storage_type   The storage type, which corresponds to the 
--		<const>MME_STORAGETYPE_*</const> types defined in 
--		<fname sh>mme/interface.h</fname>.
--  @field lastseen       The last time the mediastore was seen by the MME.  
--                        If there is no RTC in the system, this value will increment 
--                        each time the mediastore is seen, but it will not show the
--						  true time.
--  @field capabilities   The capabilities of this mediastore (for example, can it be
--		 explored or synchronized?).  These capabilities correspond to the 
--		<const>MME_MSCAP_*</const> type defined in <fname sh>mme/interface.h</fname>.
--  @field name           The name of the mediastore (for example, 
--						  <quote>memory stick</quote>. This field may be null if the
--                        mediastore name cannot be determined.
--  @field identifier     A unique identifier, such as the FAT serial number.  Set to
--                        NULL to flag the mediastore as invalid and ready to be
--                        deleted in the background.
--  @field driver_identifier  A unique identifier, as provided by the device driver.
--  @field mountpath      The mounted path of the mediastore.
--  @field trksessionid   The last tracksession that was saved on this mediastore.
--  @field active         Indicates if a mediastore is active, or if a slot change 
--                        is required. A mediastore can not be active if it is not 
--						  available:
--	      					  	* 0 = not active, 
--		      				  	* 1 = active (i.e. currently active slot in a changer)
--  @field location       The location of the device where the mediastore is currently
--						  inserted: 
--	      					  	* empty = not currently inserted in a slot, or is in 
--                                   a device for which location has no meaning
--		      				  	* non-empty = location string that has meaning only to
--                           the device (devices that only support one location 
--                           will always be set to empty)
--  @field last_sync      The time (in nanoseconds from the reference) of the last
--                        synchronization attempt of any time on the mediastore.
--  @field syncflags      Indicates which synchronizations have been completed on the
--                        mediastore:
--                         * 0 = none (not synchronized)
--                         * 1 = pass 1 (files)
--                         * 2 = pass 2 (metadata)
--                         * 4 = pass 3 (playlists)
--                         * others to be determined
--  @field supported      Indicates if the device is supported:
--                         * 0 = not supported
--                         * 1 = supported
--  @field concurrency    Indicates how many concurrent readers are supported by the
--                        mediastore:  1=<quote>one reader</quote>,
--						  2=<quote>two readers</quote>, etc.
--  @field metadatapluginid The metadataplugin that was used to sync the
--                         mediastore. 0 means not specified.
--  @field mssname        Internal use only.  The MSS plugin that handles this mediastore.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE mediastores (
      msid           INTEGER PRIMARY KEY AUTOINCREMENT,
      slotid         INTEGER DEFAULT 0 NOT NULL REFERENCES slots,
      available      INTEGER DEFAULT 0 NOT NULL,
      storage_type   INTEGER DEFAULT 0 NOT NULL,
      trksessionid   INTEGER DEFAULT 0 NOT NULL REFERENCES trksessions,
      lastseen       INTEGER DEFAULT 0 NOT NULL,
      capabilities   INTEGER DEFAULT 0 NOT NULL,
      active         INTEGER DEFAULT 0 NOT NULL,
      location       TEXT,
      syncflags      INTEGER DEFAULT 0 NOT NULL,
      concurrency    INTEGER DEFAULT 1 NOT NULL,
      supported      INTEGER DEFAULT 1 NOT NULL,
      last_sync      INTEGER DEFAULT 0 NOT NULL,
      metadatapluginid INTEGER DEFAULT 0 NOT NULL REFERENCES metadataplugins,
      mssname        TEXT    NOT NULL,
      name           TEXT DEFAULT NULL,
      identifier     TEXT,
      driver_identifier TEXT,
      mountpath      TEXT NOT NULL
      );

CREATE INDEX mediastores_identifier_index ON mediastores(identifier);
CREATE INDEX mediastores_driver_identifier_index ON mediastores(driver_identifier);
CREATE INDEX mediastores_active_index ON mediastores(active);


-- *******************************************************************************
-- *******************************************************************************
--                      @table metadataplugins
--  The <fname>metadataplugins</fname> table lists the metadata syncronizers
--  known to the MME.
--
--  @field metadatapluginid  The metadata plugin ID.
--  @field name              The name of the metadata plugin.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE metadataplugins (
      metadatapluginid    INTEGER PRIMARY KEY AUTOINCREMENT,
      name                TEXT NOT NULL
      );


-- *******************************************************************************
-- *******************************************************************************
--                       @table Playlists
--  The <fname>playlists</fname> table holds playlists that your application can
--  convert into track sessions and play.  A playlist is a collection of media tracks.
--  Each playlist is defined by an SQL statement that queries the library for tracks
--  that meet some criteria.  Alternately, the SQL statement may query the
--  <fname>playlistdata</fname> table, which can contain an arbitrary selection of
--  tracks, grouped by a matching playlist ID.
--
--  @field plid             The playlist ID.
--  @field ownership        Indicates who owns this playlist:
-- 								 * 0 = owned by the MME
--								    * 1 = owned by the device
--								    * 2 = owned by the user
--  @field folderid         The ID of the folder that the playlist is in.
--  @field msid             A link to a mediastore. If this playlist belongs to more 
-- 		                    than one mediastore, then this msid is 0.
--  @field mode             The playlist mode:
-- 								 * 0 = library mode
--  @field seen             Indicates that the file was seen during the latest
--							synchronization. This field is set to 0 at the beginning 
--							of a synchronization, then set to 1 when the file is found.
--  @field date_modified    The date this playlist was last modified.
--  @field size             The size of the playlist file on the device.
--  @field filename         If the playlist points to a device, the filename of the
--                          playlist on the device.  This name is a path relative to 
--							the basepath of the folder.
--  @field accurate         If this field is set to 1, the playlist is accurate.
--  @field last_sync        The time (in nanoseconds from the reference) of the
--                          last playlist (pass 3) synchronization attempt for the
--							playlist.
--  @field name             The playlist name.
--  @field signature        md5 hash of the playlist.
--  @field statement        An SQL statement that returns a list of file IDs 
--							(<var>fid</var>s), either from the <fname>library</fname>
--							table, or from the <fname>playlistdata</fname> table. 

-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE playlists (
      plid             INTEGER PRIMARY KEY AUTOINCREMENT,
      ownership        INTEGER DEFAULT 0 NOT NULL,
      folderid         INTEGER DEFAULT 0 NOT NULL REFERENCES folders,
      msid             INTEGER DEFAULT 0 NOT NULL REFERENCES mediastores,
      mode             INTEGER DEFAULT 0 NOT NULL,
      seen             INTEGER DEFAULT 1 NOT NULL,
      date_modified    INTEGER DEFAULT 0 NOT NULL,
      accurate         INTEGER DEFAULT 0 NOT NULL,
      last_sync        INTEGER DEFAULT 0 NOT NULL,
      size             INTEGER DEFAULT 0 NOT NULL,
      signature        TEXT DEFAULT '0' NOT NULL,
      filename         TEXT DEFAULT '' NOT NULL,
      name             TEXT NOT NULL,
      statement        TEXT
      );


-- *******************************************************************************
-- *******************************************************************************
--                          @table trksessions
-- The <fname>trksessions</fname> table stores track sessions, which are lists of
-- file IDs(<var>fid</var>s) that the MME can access and play. A track session can
-- be generated by using a playlist, or by any query to the <fname>library</fname>
-- table that results in a list of file IDs (selecting all tracks by an artist, 
-- for example).
-- <caution>Your application shouldn't write to this table directly. It can create
-- track sessions by calling the <xref xid="api/mme_newtrksession.html">
-- <func>mme_newtrksession</func></xref> function.
--
-- <p>The fields in the <fname>trksessions</fname> table should only be accessed
-- through MME function calls. The MME may cache some of the values in this table,
-- so if the client application reads this table directly it may have incorrect data.
-- </caution>
-- @field zoneid         The ID of the control context with which this track session
--						 is associated.
-- @field track_offset   Internal use only.
-- @field saved_offset   The saved fid used to resume the trksession (0 = not saved).
-- @field savedposition  The saved position in a <var>fid</var>/<var>bid</var> that
--						 can be used for resuming playback.
-- @field mode           The track session mode:
--                        * 0 = library mode
-- @field tvcomplete     Indicates if the track view was finished loading:
--						 * 0 = no
--						 * 1 = yes
-- @field statement      The SQL statement that results in a list of file IDs that 
--		 				 the track session plays.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE trksessions (
      trksessionid   INTEGER PRIMARY KEY AUTOINCREMENT,
      track_offset   INTEGER DEFAULT 0 NOT NULL,
      saved_offset   INTEGER DEFAULT 0 NOT NULL,
      savedposition  BLOB DEFAULT 0 NOT NULL,
      mode           INTEGER DEFAULT 0 NOT NULL,
      random         INTEGER NOT NULL DEFAULT 0,
      repeat         INTEGER NOT NULL DEFAULT 0,
      tvcomplete     INTEGER NOT NULL DEFAULT 0,
      statement      TEXT NOT NULL
      );


-- *******************************************************************************
-- *******************************************************************************
--        @table encodeformats
--
-- The <fname>encodeformats</fname> table defines encode formats that can be used 
-- by the MME.
-- Note that codecs that support multiple mime types or multiple bitrates will have 
-- separate entries in this table.
-- @field encodeformatid The endcode format ID.
-- @field name The name for the encode format.
-- @field mime The mime type to use.
-- @field bitrate The bitrate to encode at, in kilobytes.
-- @field extension The output file extension.  
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE encodeformats (
   encodeformatid INTEGER PRIMARY KEY AUTOINCREMENT,
   bitrate        INTEGER DEFAULT 0,
   name           TEXT UNIQUE NOT NULL,
   mime           TEXT NOT NULL,
   extension      TEXT
);

-- *******************************************************************************
-- *******************************************************************************
--        @table copyqueue
--
-- The <fname>copyqueue</fname> table is a queue of files to copy from one mediastore
-- to another.  While the files are being copied, they may also be encoded 
-- (<quote>ripped</quote>).  If the files are encoded, the encode format is defined
-- by the <fname>encodeformats</fname> table.

-- @field cqid Copy queue ID.
-- @field srcfid The ID of the source file to copy.
-- @field srcmsid The ID of the source mediastore.
-- @field destmsid The ID of the destination mediastore.
-- @field destfolder The destination folder basepath name, in the format
--				     <fname>/xxxxxx/</fname>.
-- @field destfilename The destination filename.  Don't add the extension. If this 
--					   field is <const>NULL</const>, the MME will create a name.
-- @field copyflags    Copy flags supplied by user
-- @field copyattempts The number of failed copy attempts to make before removing
--					    the item from the copy queue.
-- @field encodeformatid  The encode format to use for the copy.
-- @field unknown_album  Metadata used to replace unknown album (if nonaccurate)
-- @field unknown_artist  Metadata used to replace unknown artist (if nonaccurate)
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE copyqueue (
   cqid           INTEGER PRIMARY KEY AUTOINCREMENT,
   srcfid         INTEGER NOT NULL,
   srcmsid        INTEGER NOT NULL,
   destmsid       INTEGER NOT NULL,
   copyflags      INTEGER NOT NULL DEFAULT 0,
   copyattempts   INTEGER NOT NULL DEFAULT 0,
   encodeformatid INTEGER NOT NULL DEFAULT 1 REFERENCES encodeformats,
   destfolder     TEXT,
   destfilename   TEXT,
   unknown_album  TEXT,
   unknown_artist TEXT
);



-- *******************************************************************************
-- *******************************************************************************
--        @table bookmarks
-- 
-- The <fname>bookmarks</fname> table contains information about all bookmarks for
-- file IDs.
--
--  @field bookmarkid       The bookmark ID.
--  @field fid              The file ID of the bookmarked track.
--  @field msid             The mediastore ID for the mediastore with the bookmarked
--							file.
--  @field data             Data used for resuming playback at the proper location.
--							Internal use only.
--  @field name             A name for the bookmark, specified with
--						    <xref xid="api/mme_bookmark_create.html">
--							<func>mme_bookmark_create</func></xref>.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE bookmarks (
      bookmarkid       INTEGER PRIMARY KEY AUTOINCREMENT,
      fid              INTEGER REFERENCES library,
      msid             INTEGER REFERENCES mediastores,
      name             TEXT,
      data             BLOB NOT NULL
);
CREATE INDEX bookmarks_index_fid ON bookmarks(fid);
CREATE INDEX bookmarks_index_msid ON bookmarks(msid);



-- *******************************************************************************
-- *******************************************************************************
--        @table library_extra
-- 
-- The <fname>library_extra</fname> table contains the extra columns from the
-- <fname>library</fname> table that contain dynamic information.
--
--  @field fid              The file ID that can be found in the library table.
--  @field last_played      The date this track was last played by the MME.
--  @field fullplay_count   The number of times this track has been played by the MME.
--  @field duration         The track length, in milliseconds.
--  @field copied_fid       The file ID of the copied file. This field is 0 if the
--							file has not been copied. 
--  @field playable         Indicates if the track is playable.
--  @field permanent        If this field is set to 1, the file cannot be pruned.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE library_extra (
      fid              INTEGER PRIMARY KEY REFERENCES library,
      last_played      INTEGER DEFAULT 0 NOT NULL,
      fullplay_count   INTEGER DEFAULT 0 NOT NULL,
      duration         INTEGER DEFAULT 0 NOT NULL,
      copied_fid       INTEGER DEFAULT 0 NOT NULL,
      playable         INTEGER DEFAULT 1 NOT NULL,
      permanent        INTEGER DEFAULT 0 NOT NULL
);


-- *******************************************************************************
-- *******************************************************************************
--		@table trksessionview
--
-- The <fname>trksessionview</fname> table contains a snapshot of the current track
-- session. All its fields are updated by the functions 
-- <xref xid="api/mme_settrksession.html"><func>mme_settrksession</func></xref>
-- and <xref xid="api/mme_trksessionview_update.html"><func>mme_trksessionview_update</func></xref>. 
--
-- @field sequentialid	The track file IDs (<var>fid</var>) in sequential order,
--                      based on the results of the ORDER BY clauses in the SQL 
--						statement used to create the track session.
-- @field fid			The file ID of the track.
-- @field trksessionid	The track session ID.
-- @field randomid		The track file IDs (<var>fid</var>), in pseudo-random order.
--						If random mode is turned on for the control context, the 
--						MME will play tracks in the order they appear in this field.
-- *******************************************************************************
-- *******************************************************************************


CREATE TABLE trksessionview(
	sequentialid 		INTEGER PRIMARY KEY AUTOINCREMENT,
	fid 				INTEGER NOT NULL,
	trksessionid 		INTEGER NOT NULL,
	randomid 			INTEGER
);
CREATE INDEX trksessionview_index_random ON trksessionview(trksessionid, randomid);
CREATE INDEX trksessionview_index_seq    ON trksessionview(trksessionid, sequentialid);

-- Internal use only
CREATE TABLE copy_incomplete(
	fid 				INTEGER PRIMARY KEY
);

-- *******************************************************************************
-- *******************************************************************************
--		@table mdi_image_cache
--
-- The <fname>imagecache</fname> table contains a list of all image files
-- stored in the persistent cache.
-- @field insertion_sequence	An id that keeps track of insertion order.
-- @field msid					The MSID the source image file was from.
-- @field fid					The file ID of the track.
-- @field image_index			The image index of a given track
-- @field profile_index			The profile index for a converted image. -1 not converted.
-- @field size					The size in bytes of the given index.
-- @field hit_count				The number of cache hits for this entry.
-- @field hit_sequence			A sequence number that indicates the last hit file.
-- @field file					The relative path to the file within the cache.
-- @field cache_index				An index value representing the cache for multiple caches.
-- @field ext_image				The cached image is external to the file.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE mdi_image_cache(
	insertion_sequence	INTEGER PRIMARY KEY AUTOINCREMENT,
	msid 				INTEGER NOT NULL,
	fid 				INTEGER NOT NULL,
	image_index			INTEGER NOT NULL,
	profile_index		INTEGER NOT NULL,
	size				INTEGER NOT NULL,
	hit_count			INTEGER NOT NULL,
	hit_sequence		INTEGER NOT NULL,
	file				TEXT NOT NULL,
	cache_index			INTEGER NOT NULL DEFAULT 0,
	ext_image			INTEGER NOT NULL DEFAULT 0
);


-- *******************************************************************************
-- *******************************************************************************
--                       @table Folders
-- The <fname>folders</fname> table stores the path of files found on mediastores and can be used
-- to hierarchically find folders.
--
-- @field folderid    The folder ID for the folder.
-- @field msid        The mediastore to which the folder belongs.
-- @field parentid    The parent folder for this folder.  Set to 0 if there is no
--					  parent folder. 
-- @field foldername  The name of the folder (for example, <fname>Rolling Stones</fname>).
-- @field basepath    The full path of the folder  (for example,
--                    <fname>Music/Rolling Stones</fname>).
-- @field synced      If this field is set to 1, the folder has been synchronized
--					  during the first synchronization pass.
-- @field last_sync   Reserved for the time (in nanoseconds from the reference) of
--                    the last synchronization attempt on the mediastore.
-- @field inode       Optional. The inode for the associated file.
-- @field seen        A flag to indicate if the folder was seen or not seen 
--					  during synchronization.
-- @filecount		  The number of files in the folder.
-- @foldercount		  The number of subfolders in the folder.
-- @foldersize		  The size of the folder, in bytes.
-- @signature		  For internal use only.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE folders (
   folderid          INTEGER PRIMARY KEY AUTOINCREMENT,
   msid              INTEGER REFERENCES mediastores,
   parentid          INTEGER DEFAULT 0 NOT NULL,
   synced            INTEGER DEFAULT 0 NOT NULL,
   seen              INTEGER DEFAULT 1 NOT NULL,
   filecount         INTEGER DEFAULT 0 NOT NULL,
   foldercount       INTEGER DEFAULT 0 NOT NULL,
   foldersize        INTEGER DEFAULT 0 NOT NULL,
   last_sync         INTEGER DEFAULT 0 NOT NULL,
-- inode             INTEGER DEFAULT 0 NOT NULL,
   foldername        TEXT NOT NULL,
   basepath          TEXT NOT NULL,
   signature         TEXT
);

-- *******************************************************************************
-- *******************************************************************************
--                       @table Library
--  The <fname>library</fname> table defines the media library used by the MME.
--  Each entry in this table is a media track, which you can use to build track
--  sessions and playlists. 
--  <p>
--  The <fname>library</fname> is managed by the MME, so you don't need to customize 
--  it.
--
--  @field fid              The file ID (<var>fid</var>) for the media track.
--  @field msid             The mediastore that this track is stored on.
--  @field folderid         The path in the mediastore where the track is located.
--  @field filename         The file name of the media track.
--  @field ftype            The type of the media track, which corresponds to the 
--		<const>FTYPE_*</const> types defined in <fname sh>mme/meinterface.h</fname>:
--								* 0 = unknown
--								* 1 = audio
--								* 2 = video
--								* 3 = audio and video
--								* 4 = photo
--  @field accurate         Indicates if the metadata for the track is known to be 
--							accurate.
--  @field last_sync        The time (in nanoseconds from the reference) of the
--                          last metadata synchronization attempt for the track.
--  @field seen             Indicates that the track has been identified on the mediastore.
--  @field artist_id        The ID of the track artist.
--  @field title            The track title.
--  @field album_id         The ID of the track album.
--  @field genre_id         The ID of the track genre.
--  @field year             The year of the track.
--  @field size             The size of the track, in bytes.
--  @field category_id      The ID of the track category.
--  @field composer_id      The ID of the track composer.
--  @field discnum          The disc number of the content.  This field is useful for box sets.
--  @field titlenum         The title/group number of the CDDA/DVDV/DVDA.
--  @field tracknum         The track/chapter number of the CDDA/DVDV/DVDA.
--  @field rating           The rating (0 = unkown, 1 = worst, 255 = best). Format specific rating is
--                          scaled to 1 - 255 range, for example, 1 stars = 60, 2 starts = 125, ..., 5 starts = 255)
--  @field description      An arbitrary text description of the track.
--  @field date_added       The date the track entry was added to the <fname>library</fname>
--							table.
--  @field date_modified    The date the track entry was modified in the <fname>library</fname>
--							table.
--  @field bitrate          The track bitrate.
--  @field audio_index      The audio index of the track on the DVD.
--  @field format           The format of the track, as defined by the 
--							<xref xid="api/mme_format.html"><const>MME_FORMAT_*</const></xref> values.
--  @field num_channels     The number of audio channels on the track.
--  @field language_id      The ID of the track language.
--  @field samplerate       The sampling rate, in hertz, of the audio stream.
--  @field conductor_id     The ID of the track conductor.
--  @field soloist_id       The ID of the track soloist.
--  @field ensemble_id      The ID of the track ensemble.
--  @field opus_id          The ID of the track opus.
--  @field protected        Indicates if there is DRM on the track
--  @field inode            Optional. The inode for the associated file.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE library (
      fid              INTEGER PRIMARY KEY AUTOINCREMENT,
      msid             INTEGER DEFAULT 0 NOT NULL REFERENCES mediastores,
      folderid         INTEGER DEFAULT 0 NOT NULL REFERENCES folders,
      ftype            INTEGER DEFAULT 0 NOT NULL,
      accurate         INTEGER DEFAULT 0 NOT NULL,
      last_sync        INTEGER DEFAULT 0 NOT NULL,
      seen             INTEGER DEFAULT 1 NOT NULL,
      artist_id        INTEGER DEFAULT 1 NOT NULL REFERENCES library_artists,
      album_id         INTEGER DEFAULT 1 NOT NULL REFERENCES library_albums,
      genre_id         INTEGER DEFAULT 1 NOT NULL REFERENCES library_genres,
      year             INTEGER DEFAULT 0 NOT NULL,
      size             INTEGER DEFAULT 0 NOT NULL,
      category_id      INTEGER DEFAULT 1 NOT NULL REFERENCES library_categories,
      composer_id      INTEGER DEFAULT 1 NOT NULL REFERENCES library_composers,
      discnum          INTEGER DEFAULT 0 NOT NULL,
      titlenum         INTEGER DEFAULT 0 NOT NULL,
      tracknum         INTEGER DEFAULT 0 NOT NULL,
      rating           INTEGER DEFAULT 0 NOT NULL,
      date_added       INTEGER DEFAULT 0 NOT NULL,
      date_modified    INTEGER DEFAULT 0 NOT NULL,
      bitrate          INTEGER DEFAULT 0 NOT NULL,
      audio_index      INTEGER DEFAULT 0 NOT NULL,
      format           INTEGER DEFAULT 0 NOT NULL,
      num_channels     INTEGER DEFAULT 0 NOT NULL,
      language_id      INTEGER DEFAULT 1 NOT NULL REFERENCES library_languages,
      samplerate       INTEGER DEFAULT 0 NOT NULL,
      conductor_id     INTEGER DEFAULT 1 NOT NULL REFERENCES library_conductors,
      soloist_id       INTEGER DEFAULT 1 NOT NULL REFERENCES library_soloists,
      ensemble_id      INTEGER DEFAULT 1 NOT NULL REFERENCES library_ensembles,
      opus_id          INTEGER DEFAULT 1 NOT NULL REFERENCES library_opus,
      protected        INTEGER DEFAULT 0 NOT NULL,

--    inode            INTEGER DEFAULT 0 NOT NULL,
      description      TEXT DEFAULT '' NOT NULL,
      title            TEXT DEFAULT NULL,
      filename         TEXT DEFAULT '' NOT NULL
      );

CREATE TABLE library_genres (
      genre_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      genre            TEXT UNIQUE
      );
CREATE TABLE library_artists (
      artist_id        INTEGER PRIMARY KEY AUTOINCREMENT,
      artist           TEXT UNIQUE
      );
CREATE TABLE library_albums (
      album_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      album            TEXT UNIQUE
      );
CREATE TABLE library_composers (
      composer_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      composer            TEXT UNIQUE
      );
CREATE TABLE library_conductors (
      conductor_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      conductor            TEXT UNIQUE
      );
CREATE TABLE library_soloists (
      soloist_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      soloist            TEXT UNIQUE
      );
CREATE TABLE library_ensembles (
      ensemble_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      ensemble            TEXT UNIQUE
      );
CREATE TABLE library_opus (
      opus_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      opus            TEXT UNIQUE
      );
CREATE TABLE library_categories (
      category_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      category            TEXT UNIQUE
      );
CREATE TABLE library_languages (
      language_id         INTEGER PRIMARY KEY AUTOINCREMENT,
      language            TEXT UNIQUE
      );

-- *******************************************************************************
-- *******************************************************************************
--                         @table playlistdata
-- The <fname>playlistdata</fname> table is available for storing any linear created
-- playlists.  They can be selected using the <quote>statement</quote> from the 
-- <fname>playlists</fname> table.
--
-- @field plid          The ID of the playlist to which this track belongs.
-- @field fid           The track file ID (<var>fid</var>).
-- @field oid           An order identifier.  This can be used to assign an arbitrary 
--		order to the playlist using the SQL <const>ORDER BY</const> clause.
-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE playlistdata (
      oid           INTEGER PRIMARY KEY AUTOINCREMENT,
      plid          INTEGER NOT NULL REFERENCES playlists,
      fid           INTEGER NOT NULL REFERENCES library,
      msid          INTEGER NOT NULL REFERENCES mediastores
      );

CREATE INDEX playlistdata_fid_index ON playlistdata(fid);

-- *******************************************************************************
-- *******************************************************************************
--                                 INDEXES
--
-- Below are examples of indexes. You should remove indexes that you do not use,
-- and add indexes that you do use. Performance can be greatly increased when
-- reading from tables if the columns that are being used for <const>WHERE</const>
-- and <const>ORDER BY</const> have indexes.  <const>PRIMARY KEY</const> columns 
-- do not need an index created on them.
-- However, be warned:
-- 1/ Adding indices slows down table insertion, and may significantly increase
--    synchronization times.
-- 2/ The presence of excessive indices has even been observed to increase
--    lookup times.
-- Therefore, the recommendation is to use indices sparingly and carefully.
-- *******************************************************************************
-- *******************************************************************************

--For first pass resync when there are changes (bfsrecurse; signiticant savings)
CREATE INDEX library_index_folderid_msid_filename ON library(folderid,msid,filename);

-- This helps first pass resync (bfsrecurse)
CREATE INDEX folders_index_parentid ON folders(parentid);


-- *******************************************************************************
-- *******************************************************************************
--                       @table Now Playing
--	The <fname>nowplaying</fname> table holds information about the currently playing
--  or last played track for a control context. This information is maintained by 
--  the MME: your client application can query it this table, but shouldn't write to
--  it. You can query this table when your client receives a 
--  <const>MME_EVENT_TRACKCHANGE</const> event indicating that a new track is 
--	playing.  The information may be limited by the metadata available, so some fields 
--	may not contain data for every track.
-- 	<note>The MME doesn't clear this table after a track stops playing, so if there's
--	no playing track, it contains information about the last played track.</note>
--
--  @field  ccid           The ID for the control context where the track is currently playing. 	
--  @field  playing        Reserved for future use.		
--  @field  fid            The file ID (<var>fid</var>) for the track (0 if unknown).
--  @field  msid           The ID of the mediastore with the track.
--  @field  ftype          The track's file type.  See the <fname>ftype</fname> field in the 
--		                   <xref xid="#library"><fname>library</fname> table</xref>.
--  @field  year           The track's year. 
--  @field  bitrate        The track's bitrate, in bytes per second.
--  @field  samplerate     The track's samplerate, in hertz.
--  @field  num_channels   The track's number of channels:  1=mono, 2=stereo.
--  @field  size           The track's size, in bytes.
--  @field  discnum        The track's disc number.
--  @field  tracknum       If the track is part of a collection (i.e. an album), the track's
--  @field rating          The rating (0 = unkown, 1 = worst, 255 = best).
--						   number in the collection.
--	@copied_fid			   The file ID for the copied file, placed in the 
--						   <fname>library_extra</fname> table by media copy and ripping
--						   operations. 
--  @field  filename       The filename of the track (empty string if unknown).
--  @field  artist         The track's artist.
--  @field  title          The track's title.
--  @album  album		   The track's album.
--  @field  genre          The track's genre.
--  @field  composer       The track's composer.
--  @field  conductor      The track's conductor.
--  @field  soloist        The track's soloist.
--  @field  ensemble       The track's ensemble.
--  @field  opus           The track's opus.
--  @field  category       The track's category.
--  @field  description    The track's description.

-- *******************************************************************************
-- *******************************************************************************
CREATE TABLE nowplaying (
      ccid           INTEGER PRIMARY KEY REFERENCES controlcontexts,
      playing        INTEGER DEFAULT 0 NOT NULL,
      fid            INTEGER DEFAULT 0 NOT NULL REFERENCES library,
      msid           INTEGER DEFAULT 0 NOT NULL REFERENCES mediastores,
      ftype          INTEGER DEFAULT 0 NOT NULL,
      year           INTEGER DEFAULT 0 NOT NULL,
      bitrate        INTEGER DEFAULT 0 NOT NULL,
      samplerate     INTEGER DEFAULT 0 NOT NULL,
      num_channels   INTEGER DEFAULT 0 NOT NULL,
      size           INTEGER DEFAULT 0 NOT NULL,
      discnum        INTEGER DEFAULT 0 NOT NULL,
      tracknum       INTEGER DEFAULT 0 NOT NULL,
      rating         INTEGER DEFAULT 0 NOT NULL,
      copied_fid     INTEGER DEFAULT 0 NOT NULL,
      filename       TEXT DEFAULT '' NOT NULL,
      artist         TEXT DEFAULT '',
      title          TEXT DEFAULT '',
      album          TEXT DEFAULT '',
      genre          TEXT DEFAULT '',
      composer       TEXT DEFAULT '',
      conductor      TEXT DEFAULT '',
      soloist        TEXT DEFAULT '',
      ensemble       TEXT DEFAULT '',
      opus           TEXT DEFAULT '',
      category       TEXT DEFAULT '',
      description    TEXT DEFAULT ''
      );


-- *****************
-- REQUIRED TRIGGERS
-- *****************
-- Library Extra Triggers
CREATE TRIGGER library_extra_insert AFTER INSERT ON library
	BEGIN
		INSERT INTO library_extra(fid) VALUES(NEW.fid);
	END;

CREATE TRIGGER library_extra_delete DELETE ON library
	BEGIN
		DELETE FROM library_extra WHERE fid=OLD.fid;
	END;

--
-- This section of the file is owned by the integrator.  It can be customized
-- in any way, and written or read in any way.  The MME itself does not use
-- anything in this section.  It is maintained purely by having the triggers
-- create and delete rows as the master tables have theirs inserted and
-- deleted.
--
-- As there is no dependency from the MME on this file and it's contents,
-- triggers can be created to handle updates also.
--

-- *******************************************************************************
-- *******************************************************************************
--                       @table mediastores_custom
-- The <fname>mediastores_extra</fname> table is an optional extension to the 
-- <fname>mediastores</fname> table.  It should have an <var>msid</var> column so 
-- that it can be joined with the <var>library</var> table where 
-- <var>msid</var>=<var>msid</var>.
--
-- You should create triggers so that when a row is added to or removed from the 
-- <fname>mediastores</fname> table it is also added to or removed from this table.
-- 
-- *******************************************************************************
-- *******************************************************************************
-- CREATE TABLE mediastores_custom (
--     msid            INTEGER PRIMARY KEY
-- );


-- *******************************************************************************
-- *******************************************************************************
--                       @table library_custom
-- The <fname>library_custom</fname> table is an optional extension to the 
-- <fname>library</fname> table.  It should have an <var>fid</var> column so that it
-- can be joined with the <fname>library</fname> table where 
-- <var>fid</var>=<var>fid</var>, adding this table's columns to the main 
-- <fname>library</fname> table.
--
-- Some examples of columns that could be added to the <fname>library_custom</fname>
-- table are <var>rating</var> and <var>skip_count</var>.  However, any user-defined
-- columns can be added to this table.
--
-- You should create triggers so that when a row is added to or removed from the 
-- <fname>library</fname> table it is also added to or removed from this table.
--
-- *******************************************************************************
-- *******************************************************************************
-- CREATE TABLE library_custom (
--     fid             INTEGER PRIMARY KEY
--  rating          INTEGER,
--  skip_count      INTEGER,
-- );

-- *******************************************************************************
-- *******************************************************************************
--                       @table playlistdata_custom
-- The <fname>playlistdata_custom</fname> table is an sample table placed here to
-- support application created playlists.  It has the same fields as the 
-- <fname>playlistdata</fname> table.
--   
-- See the description of the <fname>playlistdata</fname> table for information
-- about this table and how it can be used.
--
-- *******************************************************************************
-- *******************************************************************************
-- CREATE TABLE playlistdata_custom(
--       plid          INTEGER NOT NULL REFERENCES playlists,
--       fid           INTEGER NOT NULL REFERENCES library,
--       msid          INTEGER NOT NULL REFERENCES mediastores,
--       oid           INTEGER PRIMARY KEY AUTOINCREMENT -- Order identifier
-- );


-- *****************
-- Optional TRIGGERS
-- *****************
---- Library Custom Triggers
--CREATE TRIGGER library_custom_insert AFTER INSERT ON library
--    BEGIN
--        INSERT INTO library_custom(fid) VALUES(NEW.fid);
--    END;
--
--CREATE TRIGGER library_custom_delete DELETE ON library
--    BEGIN
--        DELETE FROM library_custom WHERE fid=OLD.fid;
--    END;
--
---- Mediastore Custom Triggers
--CREATE TRIGGER mediastores_custom_insert AFTER INSERT ON mediastores
--    BEGIN
--        INSERT INTO mediastores_custom(msid) VALUES(NEW.msid);
--    END;
--
--CREATE TRIGGER mediastores_custom_delete DELETE ON mediastores
--    BEGIN
--        DELETE FROM mediastores_custom WHERE msid=OLD.msid;
--    END;
--
---- Playlistdata Custom Trigger
--CREATE TRIGGER playlistdata_custom_delete DELETE ON playlists
--    BEGIN
--        DELETE FROM playlistdata_custom WHERE plid=OLD.plid;
--    END;

CREATE INDEX library_index_msid ON library(msid);

COMMIT;
