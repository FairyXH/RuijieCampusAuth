'use strict';
'require view';
'require form';
'require fs';
'require poll';
'require uci';

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('n2n'),
			fs.exec('/usr/sbin/n2n-status').catch(function() {
				return { stdout: '{}' };
			})
		]);
	},

	render: function(data) {
		var status = {};
		try {
			status = JSON.parse(data[1].stdout || '{}');
		} catch (e) {}

		var m = new form.Map('n2n', _('N2N'),
			_('Lightweight peer-to-peer virtual LAN. Edges connect through a supernode; the supernode can be public or self-hosted. The built-in Speck cipher needs no OpenSSL.'));

		var s = m.section(form.NamedSection, 'main', 'n2n', _('Edge'));
		s.anonymous = true;

		var o = s.option(form.Flag, 'enabled', _('Enable'));
		o.rmempty = false;

		o = s.option(form.Value, 'community', _('Community'),
			_('Network name. Edges with the same community and key join the same virtual LAN.'));
		o.rmempty = false;

		o = s.option(form.Value, 'key', _('Key'), _('Shared encryption key.'));
		o.password = true;

		o = s.option(form.Value, 'device', _('Interface name'), _('Default n2n0.'));
		o.placeholder = 'n2n0';

		o = s.option(form.Value, 'ip', _('Tunnel address'),
			_('For example 10.2.0.1/24.'));
		o.placeholder = '10.2.0.1/24';

		o = s.option(form.Value, 'supernode', _('Supernode'),
			_('host:port, for example n2n.example.net:7777.'));
		o.placeholder = 'host:7777';

		o = s.option(form.ListValue, 'cipher', _('Cipher'));
		o.value('3', _('Speck (built-in, no OpenSSL)'));
		o.value('1', _('AES (needs OpenSSL)'));
		o.value('2', _('ChaCha20 (needs OpenSSL)'));
		o.default = '3';

		o = s.option(form.Flag, 'forwarding', _('Forward LAN traffic'),
			_('Allow the edge to route between the tunnel and the LAN (needs firewall forwarding).'));

		var sn = m.section(form.NamedSection, 'supernode', 'supernode', _('Local supernode'));
		sn.anonymous = true;

		o = sn.option(form.Flag, 'enabled', _('Run a supernode'));
		o = sn.option(form.Value, 'port', _('Port'));
		o.placeholder = '7777';
		o = sn.option(form.Value, 'community_file', _('Community list file'),
			_('Optional file with allowed community names, one per line.'));

		function td(id, value) {
			return E('td', { 'class': 'td', 'id': id }, value);
		}

		function tr(label, value) {
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td', 'width': '30%' }, label),
				value
			]);
		}

		var st = E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, _('Status')),
			E('table', { 'class': 'table' }, [
				tr(_('Edge'), td('n2n-state', status.running ? _('Running') : _('Stopped'))),
				tr(_('Supernode'), td('n2n-snode', status.supernode ? _('Running') : _('Stopped'))),
				tr(_('Interface'), td('n2n-iface', status.iface || '-')),
				tr(_('Address'), td('n2n-addr', status.addr || '-'))
			])
		]);

		poll.add(function() {
			return fs.exec('/usr/sbin/n2n-status').then(function(r) {
				var s = {};
				try {
					s = JSON.parse(r.stdout || '{}');
				} catch (e) {}
				var set = function(id, v) {
					var el = document.getElementById(id);
					if (el)
						el.textContent = v;
				};
				set('n2n-state', s.running ? _('Running') : _('Stopped'));
				set('n2n-snode', s.supernode ? _('Running') : _('Stopped'));
				set('n2n-iface', s.iface || '-');
				set('n2n-addr', s.addr || '-');
			}).catch(function() {});
		}, 5);

		return m.render().then(function(mapNode) {
			return E('div', {}, [st, mapNode]);
		});
	}
});
