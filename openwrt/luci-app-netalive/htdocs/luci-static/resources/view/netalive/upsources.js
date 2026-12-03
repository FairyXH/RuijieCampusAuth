'use strict';
'require view';
'require form';
'require fs';
'require uci';
'require ui';

return view.extend({
	load: function() {
		return uci.load('netalive');
	},

	probeOne: function(sid) {
		var url = uci.get('netalive', sid, 'url') || '';
		var name = uci.get('netalive', sid, 'name') || url;
		if (!url)
			return Promise.resolve();

		ui.showModal(_('Testing %s').format(name), [
			E('p', {}, _('Probing for 3 seconds…'))
		]);

		return fs.exec('/usr/sbin/netalive',
			[ 'probe', '--direction', 'up', '--url', url, '--json' ])
			.then(function(result) {
				var r = {};
				try {
					var list = JSON.parse(result.stdout || '[]');
					r = list[0] || {};
				} catch (e) {}

				var body;
				if (r.ok) {
					body = E('p', {}, [
						_('Result: %.2f Mbps, %.1f MiB transferred')
							.format((r.achieved_bps || 0) / 1e6, (r.bytes || 0) / 1048576)
					]);
				} else {
					body = E('p', {}, [
						_('Failed: %s').format(r.error || _('no data'))
					]);
				}

				ui.showModal(_('Testing %s').format(name), [
					body,
					E('div', { 'class': 'right' }, [
						E('button', {
							'class': 'btn',
							'click': ui.hideModal
						}, [ _('Close') ])
					])
				]);
			})
			.catch(function(err) {
				ui.showModal(_('Testing %s').format(name), [
					E('p', {}, _('Failed: %s').format(err.message || err)),
					E('div', { 'class': 'right' }, [
						E('button', {
							'class': 'btn',
							'click': ui.hideModal
						}, [ _('Close') ])
					])
				]);
			});
	},

	render: function() {
		var self = this;

		var m = new form.Map('netalive', _('Upload sources'),
			_('Endpoints that accept a long chunked POST of random data. ' +
			  'Use the node-pool import below to add probed speedtest.cn ' +
			  'backends automatically, or run one yourself (e.g. ' +
			  'librespeed/speedtest-go) and add it here. ' +
			  'Order in the list is the fallback priority.'));

		var s = m.section(form.GridSection, 'upsource', _('Upload source list'));
		s.addremove = true;
		s.anonymous = true;
		s.sortable = true;

		var o = s.option(form.Value, 'name', _('Name'));
		o.rmempty = false;
		o.placeholder = 'my sink';

		o = s.option(form.Value, 'url', _('URL'));
		o.datatype = 'url';
		o.rmempty = false;
		o.placeholder = 'http://vps.example:8989/upload';

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.default = '1';

		o = s.option(form.Button, '_probe', _('Test'));
		o.inputtitle = _('Test');
		o.onclick = function(ev, sid) {
			self.probeOne(sid);
			return false;
		};

		var importBtn = E('button', {
			'class': 'btn cbi-button cbi-button-add',
			'click': ui.createHandlerFn(self, 'handleImport')
		}, [ _('Import from node pool') ]);

		var importDescr = E('div', { 'class': 'cbi-map-descr' },
			_('Fetches the speedtest.cn pool (via jsdelivr), resolves nodes ' +
			  'with public DNS, probes upload endpoints and writes the best ' +
			  'ones. Takes about 30 seconds; the daemon picks them up ' +
			  'automatically.'));

		return Promise.resolve(m.render()).then(function(formNode) {
			return E('div', {}, [
				importBtn,
				importDescr,
				formNode
			]);
		});
	},

	handleImport: function(ev) {
		ui.showModal(_('Importing from node pool'), [
			E('p', {}, _('Probing nodes, about 30 seconds…'))
		]);

		return fs.exec('/usr/sbin/netalive', [ 'nodes', '--json' ])
			.then(function(result) {
				var imported = [];
				try {
					imported = JSON.parse(result.stdout || '[]');
				} catch (e) {}

				var rows = [
					E('tr', { 'class': 'tr table-titles' }, [
						E('th', { 'class': 'th' }, _('Name')),
						E('th', { 'class': 'th' }, _('Measured')),
						E('th', { 'class': 'th' }, _('URL'))
					])
				];
				imported.forEach(function(item) {
					rows.push(E('tr', { 'class': 'tr' }, [
						E('td', { 'class': 'td' }, item.name || '-'),
						E('td', { 'class': 'td' }, '%.2f Mbps'.format((item.achieved_bps || 0) / 1e6)),
						E('td', { 'class': 'td' }, item.url || '-')
					]));
				});
				if (!imported.length)
					rows.push(E('tr', { 'class': 'tr' }, [
						E('td', { 'class': 'td', 'colspan': 3 }, _('No usable node found')) ]));

				ui.showModal(_('Imported sources'), [
					E('table', { 'class': 'table' }, rows),
					E('div', { 'class': 'right' }, [
						E('button', {
							'class': 'btn',
							'click': function() {
								ui.hideModal();
								window.location.reload();
							}
						}, [ _('Close') ])
					])
				]);
			})
			.catch(function(err) {
				ui.showModal(_('Importing from node pool'), [
					E('p', {}, _('Failed: %s').format(err.message || err)),
					E('div', { 'class': 'right' }, [
						E('button', {
							'class': 'btn',
							'click': ui.hideModal
						}, [ _('Close') ])
					])
				]);
			});
	}
});
