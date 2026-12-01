/**
 * @file This is run in integration.sh, which prepares the structure and data
 */

import {expect} from 'chai';
import Pep, {CellEntry, ClientConfig, getColumnModes, getEffectiveAccessModes, InitConfig, ListColumnsQuery} from "./pep.mjs";
import {binaryToString, byteStreamToString, deleteObjects} from "./utils.mjs";

const isNode = !!globalThis.process;

let mainExited = false;
if (isNode) {
  process.on('beforeExit', () => {
    if (!mainExited && !process.exitCode) {
      process.exitCode = 13;
      console.error('\nUnexpected exit: Either Node.js was terminated or ' +
          'it prevented a hang due to a Promise that can never be fulfilled');
    }
  });
}
after(() => {
  mainExited = true;
});

interface OAuthTokenSecretFile {
  OAuthTokenSecret: string;
}

describe('Pep', () => {
  let pep!: Pep;
  let tokenSecretObj!: OAuthTokenSecretFile;
  let currentUserGroup: string | undefined;

  /** Authenticate as `userGroup`, unless already authenticated as it. Call this in `before()` of each suite. */
  async function authenticateAs(userGroup: string) {
    if (currentUserGroup === userGroup) {
      return;
    }
    await pep.runHandleWasmException(async () => {
      console.debug(`Authenticating as ${userGroup}`);
      await pep.authenticateWithToken(pep.internalGenerateToken(tokenSecretObj.OAuthTokenSecret, userGroup));
      console.debug('Authenticated');
    });
    currentUserGroup = userGroup;
  }

  before(async () => {
    console.debug('Loading config');
    let pepCreateArgs: InitConfig;
    if (isNode) {
      // Node.js cannot `fetch` `file:` URLs (yet)
      const [fs, fsp, consumers] = await Promise.all([
          import('node:fs'),
          import('node:fs/promises'),
          import('node:stream/consumers'),
      ]);
      const [
        clientConfig,
        CaCertificateFile,
        ShadowPublicKeyFile,
        tokenSecretObj0
      ] = await Promise.all([
        consumers.json(fs.createReadStream(new URL('../dist-test/ClientConfig.json', import.meta.url), 'utf8')) as Promise<ClientConfig>,
        fsp.readFile(new URL('../dist-test/rootCA.cert', import.meta.url), 'utf8'),
        fsp.readFile(new URL('../dist-test/ShadowAdministration.pub', import.meta.url), 'utf8'),
        consumers.json(fs.createReadStream(new URL('../dist-test/OAuthTokenSecret.json', import.meta.url), 'utf8')) as Promise<OAuthTokenSecretFile>,
      ]);
      tokenSecretObj = tokenSecretObj0;
      clientConfig.ProjectConfigFile = '';

      pepCreateArgs = {
        clientConfig,
        configFileContentOverrides: {
          CaCertificateFile,
          ShadowPublicKeyFile,
        },
      };
    } else {
      tokenSecretObj = await fetch(new URL('../dist-test/OAuthTokenSecret.json', import.meta.url))
          .then(r => r.json()) as OAuthTokenSecretFile;
      pepCreateArgs = {
        clientConfig: new URL('../dist-test/ClientConfig.json', import.meta.url),
      };
    }

    pepCreateArgs = {
      ...pepCreateArgs,
      logLevel: 'verbose',
    };

    console.debug('Initializing Pep');
    pep = await Pep.create(pepCreateArgs);
    console.debug('Pep initialized');
  });
  after(async () => {
    await pep?.delete();
  });

  describe('#listColumns()', () => {
    before(() => authenticateAs('Research Assessor'));

    /** @returns The modes per test column group returned by listColumns */
    async function listTestColumnGroupModes(query?: ListColumnsQuery) {
      const columnGroups = await pep.runHandleWasmException(() => pep.listColumns(query));
      return Object.fromEntries(columnGroups
          .filter(group => ['WasmTestColumnGroup', 'WasmTestMetaColumnGroup'].includes(group.name))
          .map(group => [group.name, group.modes]));
    }

    it('should return the name, modes and columns for every column group', async () => {
      const columnGroups = await pep.runHandleWasmException(() => pep.listColumns());
      expect(columnGroups).to.containSubset([
        {
          name: 'WasmTestColumnGroup',
          columns: ['WasmTestColumn'],
        },
        {
          name: 'ParticipantInfo',
          modes: {read: true, readMeta: true},
          columns: ['ParticipantInfo'],
        },
        {
          name: 'ParticipantIdentifier',
          modes: {read: true, readMeta: true},
          columns: ['ParticipantIdentifier'],
        },
      ]);
    });

    it('should return all accessible column groups with implied modes by default', async () => {
      expect(await listTestColumnGroupModes()).to.deep.equal({
        WasmTestColumnGroup: {read: true, readMeta: true, write: true, writeMeta: false},
        WasmTestMetaColumnGroup: {read: false, readMeta: true, write: true, writeMeta: true},
      });
    });

    it('should leave out implied modes when includeImplicitlyGranted is false', async () => {
      expect(await listTestColumnGroupModes({includeImplicitlyGranted: false})).to.deep.equal({
        WasmTestColumnGroup: {read: true, readMeta: false, write: true, writeMeta: false},
        WasmTestMetaColumnGroup: {read: false, readMeta: true, write: false, writeMeta: true},
      });
    });

    it('should only return column groups with all required modes', async () => {
      expect(Object.keys(await listTestColumnGroupModes({requireModes: {write: true, writeMeta: true}})))
          .to.deep.equal(['WasmTestMetaColumnGroup']);
    });
  });

  describe('#listSubjectGroups()', () => {
    before(() => authenticateAs('Research Assessor'));

    it('should list the name and modes of each subject group', async () => {
      expect(await pep.runHandleWasmException(() => pep.listSubjectGroups())).to.containSubset([
        {name: '*', modes: {access: true}},
        {name: 'WasmTestSubjectGroup', modes: {access: true, enumerate: true}},
        {name: 'WasmTestEnumerateSubjectGroup', modes: {access: false, enumerate: true}},
      ]);
    });
  });

  describe('#list()', () => {
    before(() => authenticateAs('Research Assessor'));

    context('given a subject group and column group', () => {
      let entries: CellEntry[] | undefined;
      after(() => entries && deleteObjects(entries));

      it('should list cells with metadata', async () => {
        return pep.runHandleWasmException(async () => {
          entries = await Array.fromAsync(pep.list({
            subjectGroups: ['WasmTestSubjectGroup'],
            columnGroups: ['WasmTestColumnGroup'],
          }));
          const entriesSimple = entries.map(entry => ({
            id: entry.id,
            subjectLocalPseudonym: entry.subjectLocalPseudonym,
            column: entry.column,
            fileSize: entry.fileSize,
            partialMetadata: Object.fromEntries(
                [...entry.partialMetadataView().entries()]
                    .map(([key, value]) =>
                        [key, value !== undefined ? binaryToString(value) : null])
            ),
          }));
          try {
            expect(entriesSimple).satisfies(
                function entries_should_have_correct_column_name(entries: typeof entriesSimple) {
              return entries.every(entry => entry.column === 'WasmTestColumn');
            });
            expect(entriesSimple).satisfies(
                function includes_entry_with_the_data_for_the_small_subject(entries: typeof entriesSimple) {
              return entries.some(entry =>
                  entry.partialMetadata['fileExtension'] === '.small'
                  && entry.fileSize === 'Some small test data!'.length);
            });
            expect(entriesSimple).satisfies(
                function includes_entry_with_the_data_for_the_large_subject(entries: typeof entriesSimple) {
              return entries.some(entry =>
                  entry.partialMetadata['fileExtension'] === '.large'
                  && entry.fileSize === 'Larger test data!\n'.length * 120_000);
            });
          } catch (ex) {
            console.log(entriesSimple); // For debugging
            throw ex;
          }
        });
      });
    });

    context('given mode read-meta and a column group without read access', () => {
      let entries: CellEntry[] | undefined;
      after(() => entries && deleteObjects(entries));

      it('should list cells', async () => {
        return pep.runHandleWasmException(async () => {
          entries = await Array.fromAsync(pep.list({
            subjectGroups: ['WasmTestSubjectGroup'],
            columnGroups: ['WasmTestMetaColumnGroup'],
            mode: 'read-meta',
          }));
          expect(entries.map(entry => binaryToString(entry.partialMetadataView().get('fileExtension') ?? new Uint8Array())))
              .to.include('.meta');
        });
      });
    });

    context('given a subject Origin ID and column group', () => {
      let entries: CellEntry[] | undefined;
      after(() => entries && deleteObjects(entries));

      it('should list cells with metadata', async () => {
        return pep.runHandleWasmException(async () => {
          entries = await Array.fromAsync(pep.list({
            subjects: ['WasmTestSubjectSmall'], // Pass origin ID
            columnGroups: ['WasmTestColumnGroup'],
          }));
          expect(entries).has.length(1);
          const [entry] = entries as [CellEntry];
          expect(binaryToString(entry.partialMetadataView().get('fileExtension') ?? new Uint8Array()))
              .equals('.small', 'Got back wrong fileExtension');
        });
      });
    });
  });

  describe('#retrieve()', () => {
    before(() => authenticateAs('Research Assessor'));

    context('given a subject group and column group', () => {
      let entries: CellEntry[] | undefined;
      after(() => entries && deleteObjects(entries));

      it('should retrieve cells with data', () => {
        return pep.runHandleWasmException(async () => {
          entries = await Array.fromAsync(pep.list({
            subjectGroups: ['WasmTestSubjectGroup'],
            columnGroups: ['WasmTestColumnGroup'],
          }));
          const smallEntry = entries.find(entry => binaryToString(entry.partialMetadataView().get('fileExtension') ?? new Uint8Array()) === '.small'),
              largeEntry = entries.find(entry => binaryToString(entry.partialMetadataView().get('fileExtension') ?? new Uint8Array()) === '.large');
          expect(smallEntry).to.exist;
          expect(largeEntry).to.exist;

          for await (using data of pep.retrieve([smallEntry!, largeEntry!])) {
            let expectedContent: string;
            switch (data.entry.id) {
              case smallEntry!.id:
                expectedContent = 'Some small test data!';
                break;
              case largeEntry!.id:
                expectedContent = Array(120_000).fill('Larger test data!\n').join('');
                break;
            }
            const content = await byteStreamToString(data.content);
            expect(content).equals(expectedContent!, 'Wrong cell data');
          }
        });
      });
    });
  });

  describe('#findSubjectByReferenceId()', () => {
    before(() => authenticateAs('Research Assessor'));

    // Without study context, so every registered subject gets one
    const referenceIdColumn = 'ShortPseudonym.Visit1.FMRI';

    // Arrays from listings that should find a single entry
    let referenceIdEntry: CellEntry[] = [];
    after(() => deleteObjects(referenceIdEntry));
    let identifierEntry: CellEntry[] = [];
    after(() => deleteObjects(identifierEntry));

    it('should find the subject of one of its reference IDs', () => pep.runHandleWasmException(async () => {
      // The integration test setup generated the subject's reference IDs
      referenceIdEntry = await Array.fromAsync(
          pep.list({subjects: ['WasmTestSubjectSmall'], columns: [referenceIdColumn]}));
      expect(referenceIdEntry).to.have.length(1);
      let referenceId = '';
      for await (using data of pep.retrieve(referenceIdEntry)) {
        referenceId = await byteStreamToString(data.content);
      }

      const found = await pep.findSubjectByReferenceId(referenceId);
      // Check that it is WasmTestSubjectSmall, by the participant identifier the integration test setup stored for it
      identifierEntry = await Array.fromAsync(pep.list({subjects: [found], columns: ['ParticipantIdentifier']}));
      expect(identifierEntry).to.have.length(1);
      let identifier = '';
      for await (using data of pep.retrieve(identifierEntry)) {
        identifier = await byteStreamToString(data.content);
      }
      expect(identifier).to.equal('WasmTestSubjectSmall');
    }));
  });

  describe('user management', () => {
    const suffix = crypto.randomUUID();
    const uid = `weblib-test-user-${suffix}`;
    const otherUid = `weblib-test-user-other-${suffix}`;
    const userGroup = `WeblibTestUserGroup-${suffix}`;
    const expiration = new Date();
    expiration.setFullYear(expiration.getFullYear() + 1);

    /** @returns The identifiers of the test user */
    async function listTestUserIds() {
      const {users} = await pep.listUsers({userFilter: suffix});
      return users.map(({displayId, primaryId, otherUids}) => ({displayId, primaryId, otherUids}));
    }

    before(() => authenticateAs('Access Administrator'));
    after(async () => {
      // Remove what is left if the test failed halfway. Steps that are not applicable fail, which is ignored
      for (const step of [
        () => pep.removeUserFromGroup(uid, userGroup),
        () => pep.removeUserFromGroup(otherUid, userGroup),
        () => pep.removeUser(uid),
        () => pep.removeUser(otherUid),
        () => pep.removeUserGroup(userGroup),
      ]) {
        await pep.runHandleWasmException(step).catch(() => {});
      }
    });

    it('should create, modify and remove users and user groups', () => pep.runHandleWasmException(async () => {
      await pep.createUserGroup({name: userGroup, maxAuthValiditySeconds: 3600});
      await pep.createUser(uid);
      await pep.addUserToGroup(uid, userGroup, expiration);
      expect(await pep.listUsers({userFilter: suffix})).to.deep.equal({
        users: [{displayId: uid, primaryId: undefined, otherUids: [], groups: [{userGroup, expiration}]}],
        userGroups: [{name: userGroup, maxAuthValiditySeconds: 3600}],
      });

      await pep.modifyUserGroup({name: userGroup});
      await pep.updateUserGroupExpiration(uid, userGroup, null);
      expect(await pep.listUsers({userFilter: suffix})).to.deep.equal({
        users: [{displayId: uid, primaryId: undefined, otherUids: [], groups: [{userGroup, expiration: undefined}]}],
        userGroups: [{name: userGroup, maxAuthValiditySeconds: undefined}],
      });

      await pep.addUserIdentifier(uid, otherUid, {isPrimaryId: true});
      expect(await listTestUserIds()).to.deep.equal([{displayId: uid, primaryId: otherUid, otherUids: []}]);

      await pep.unsetUserPrimaryId(otherUid);
      await pep.setUserDisplayId(otherUid);
      expect(await listTestUserIds()).to.deep.equal([{displayId: otherUid, primaryId: undefined, otherUids: [uid]}]);

      await pep.setUserPrimaryId(uid);
      expect(await listTestUserIds()).to.deep.equal([{displayId: otherUid, primaryId: uid, otherUids: []}]);

      await pep.removeUserIdentifier(uid);
      expect(await listTestUserIds()).to.deep.equal([{displayId: otherUid, primaryId: undefined, otherUids: []}]);

      await pep.removeUserFromGroup(otherUid, userGroup);
      await pep.removeUser(otherUid);
      await pep.removeUserGroup(userGroup);
      expect(await listTestUserIds()).to.be.empty;
      expect((await pep.listUsers({groupFilter: userGroup})).userGroups).to.be.empty;
    }));
  });

  describe('data administration', () => {
    const suffix = crypto.randomUUID();
    const column = `WeblibTestColumn-${suffix}`;
    const columnGroup = `WeblibTestColumnGroup-${suffix}`;
    const subjectGroup = `WeblibTestSubjectGroup-${suffix}`;

    /** @returns Whether the test subject group has no subjects, seen through their cells in WasmTestColumnGroup */
    async function isEmpty() {
      // The Data Administrator may list the cells of all column groups with mode read-meta
      const entries = await Array.fromAsync(pep.list({
        subjectGroups: [subjectGroup],
        columnGroups: ['WasmTestColumnGroup'],
        mode: 'read-meta',
      }));
      deleteObjects(entries);
      return entries.length === 0;
    }

    before(() => authenticateAs('Data Administrator'));
    after(async () => {
      // Remove what is left if a test failed halfway.
      await pep.runHandleWasmException(() => pep.removeColumnGroup(columnGroup, true)).catch(() => {});
      await pep.runHandleWasmException(() => pep.removeColumn(column)).catch(() => {});
      await pep.runHandleWasmException(() => pep.removeSubjectGroup(subjectGroup, true)).catch(() => {});
    });

    it('should create and remove columns and column groups', () => pep.runHandleWasmException(async () => {
      // pointInTime is in server time, these moments are in client time. Those clocks are the same in the
      // integration test, but leaving a margin is free here
      const oneMinuteMs = 60_000;
      const beforeTest = new Date(Date.now() - oneMinuteMs);

      await pep.createColumn(column);
      await pep.createColumnGroup(columnGroup);
      await pep.addColumnToGroup(column, columnGroup);

      let state = await pep.queryAccessManager({columnGroup});
      expect(state.columnGroups).to.deep.equal([{name: columnGroup, columns: [column]}]);
      expect((await pep.queryAccessManager({columnGroup, pointInTime: beforeTest})).columnGroups).to.be.empty;
      // No margin here: that would need waiting before and after this moment
      const whileInGroup = new Date();

      await pep.removeColumnFromGroup(column, columnGroup);
      state = await pep.queryAccessManager({columnGroup});
      expect(state.columnGroups).to.deep.equal([{name: columnGroup, columns: []}]);
      // The past is unchanged
      expect((await pep.queryAccessManager({columnGroup, pointInTime: whileInGroup})).columnGroups)
          .to.deep.equal([{name: columnGroup, columns: [column]}]);

      // force removes the column membership as well
      await pep.addColumnToGroup(column, columnGroup);
      await pep.removeColumnGroup(columnGroup, true);
      await pep.removeColumn(column);

      state = await pep.queryAccessManager();
      expect(state.columns).to.not.include(column);
      expect(state.columnGroups.map(group => group.name)).to.not.include(columnGroup);
    }));

    it('should create and remove subject groups, and add and remove subjects', () => pep.runHandleWasmException(async () => {
      await pep.createSubjectGroup(subjectGroup);
      expect((await pep.queryAccessManager({subjectGroup})).subjectGroups).to.deep.equal([subjectGroup]);
      expect(await isEmpty()).to.be.true;

      await pep.addSubjectToGroup(subjectGroup, 'WasmTestSubjectSmall');
      expect(await isEmpty()).to.be.false;

      await pep.removeSubjectFromGroup(subjectGroup, 'WasmTestSubjectSmall');
      expect(await isEmpty()).to.be.true;
      await pep.removeSubjectGroup(subjectGroup);

      expect((await pep.queryAccessManager()).subjectGroups).to.not.include(subjectGroup);
    }));

    it('should query the effective access modes', () => pep.runHandleWasmException(async () => {
      expect(getEffectiveAccessModes(await pep.queryAccessManager({
        columnGroup: 'WasmTestMetaColumnGroup',
        subjectGroup: 'WasmTestEnumerateSubjectGroup',
      }))).to.deep.equal({
        // Explicit rules: read-meta, write-meta
        columnGroups: [{
          columnGroup: 'WasmTestMetaColumnGroup',
          userGroup: 'Research Assessor',
          modes: {read: false, readMeta: true, write: true, writeMeta: true},
        }],
        subjectGroups: [{
          subjectGroup: 'WasmTestEnumerateSubjectGroup',
          userGroup: 'Research Assessor',
          modes: {access: false, enumerate: true},
        }],
      });
    }));
  });

  describe('access rules', () => {
    // Use a new user group, so rules of the existing groups are left alone
    const userGroup = `WeblibTestAccessRuleGroup-${crypto.randomUUID()}`;

    before(async () => {
      await authenticateAs('Access Administrator');
      await pep.runHandleWasmException(() => pep.createUserGroup({name: userGroup}));
    });
    after(async () => {
      await pep.runHandleWasmException(() => pep.removeUserGroup(userGroup));
    });

    it('should create and remove column group access rules', () => pep.runHandleWasmException(async () => {
      await pep.createColumnGroupAccessRule('WasmTestColumnGroup', userGroup, 'writeMeta');
      expect((await pep.queryAccessManager({userGroup})).columnGroupAccessRules).to.deep.equal([{
        columnGroup: 'WasmTestColumnGroup',
        userGroup,
        modes: {read: false, readMeta: false, write: false, writeMeta: true},
        impliedOnlyModes: {read: false, readMeta: false, write: true, writeMeta: false},
      }]);

      await pep.removeColumnGroupAccessRule('WasmTestColumnGroup', userGroup, 'writeMeta');
      expect((await pep.queryAccessManager({userGroup})).columnGroupAccessRules).to.be.empty;
    }));

    it('should create and remove subject group access rules', () => pep.runHandleWasmException(async () => {
      await pep.createSubjectGroupAccessRule('WasmTestSubjectGroup', userGroup, 'enumerate');
      expect((await pep.queryAccessManager({userGroup})).subjectGroupAccessRules)
          .to.deep.equal([{subjectGroup: 'WasmTestSubjectGroup', userGroup, modes: {access: false, enumerate: true}}]);

      await pep.removeSubjectGroupAccessRule('WasmTestSubjectGroup', userGroup, 'enumerate');
      expect((await pep.queryAccessManager({userGroup})).subjectGroupAccessRules).to.be.empty;
    }));
  });
});

describe('getColumnModes()', () => {
  it('should combine the modes of all column groups containing a column', () => {
    const none = {read: false, readMeta: false, write: false, writeMeta: false};
    expect(getColumnModes([
      {name: 'GroupA', modes: {...none, readMeta: true}, columns: ['y', 'x']},
      {name: 'GroupB', modes: {...none, write: true}, columns: ['x']},
    ])).to.deep.equal([
      {name: 'x', modes: {...none, readMeta: true, write: true}},
      {name: 'y', modes: {...none, readMeta: true}},
    ]);
  });
});

describe('getEffectiveAccessModes()', () => {
  it('should add the implied modes to the explicit ones', () => {
    const none = {read: false, readMeta: false, write: false, writeMeta: false};
    const subjectGroupAccessRules = [
      {subjectGroup: 'SubjectGroupA', userGroup: 'UserGroupA', modes: {access: true, enumerate: false}},
    ];
    expect(getEffectiveAccessModes({
      columns: [],
      columnGroups: [],
      columnGroupAccessRules: [{
        columnGroup: 'GroupA',
        userGroup: 'UserGroupA',
        modes: {...none, read: true, writeMeta: true},
        impliedOnlyModes: {...none, readMeta: true, write: true},
      }],
      subjectGroups: [],
      subjectGroupAccessRules,
    })).to.deep.equal({
      columnGroups: [{
        columnGroup: 'GroupA',
        userGroup: 'UserGroupA',
        modes: {read: true, readMeta: true, write: true, writeMeta: true},
      }],
      subjectGroups: subjectGroupAccessRules,
    });
  });
});
