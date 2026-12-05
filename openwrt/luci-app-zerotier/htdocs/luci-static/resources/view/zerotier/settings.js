'use strict';
'require view';
'require form';
'require fs';

function parseJSON(res) {
	if (!res || res.code !== 0 || !res.stdout)
		return null;
	try {
		return JSON.parse(res.stdout);
	} catch (e) {
		return null;
	}
}

function escapeHTML(s) {
	return String(s == null ? '' : s).replace(/[&<>"']/g, function(c) {
		return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
	});
}

function statusLabel(status) {
	switch (status) {
	case 'OK':
		return _('Connected');
	case 'ACCESS_DENIED':
		return _('Access denied — authorise this node in ZeroTier Central');
	case 'REQUESTING_CONFIGURATION':
		return _('Waiting for configuration');
	case 'NOT_FOUND':
		return _('Network not found');
	case 'PORT_ERROR':
		return _('Port error');
	case 'AUTHENTICATION_REQUIRED':
		return _('Authentication required');
	default:
		return status || _('Unknown');
	}
}

return view.extend({
	load: function() {
		return Promise.all([
			fs.exec('/usr/bin/zerotier-cli', [ '-j', 'info' ]).catch(function() { return null; }),
			fs.exec('/usr/bin/zerotier-cli', [ '-j', 'listnetworks' ]).catch(function() { return null; })
		]);
	},

	render: function(data) {
		var info = parseJSON(data[0]);
		var nets = parseJSON(data[1]);
		var m, s, o;

		m = new form.Map('zerotier', _('ZeroTier'),
			_('ZeroTier connects devices into one virtual Ethernet network regardless of where they are, ' +
			  'as long as they can reach the internet. Joining a network needs its 16-character ID and ' +
			  'an authorisation for this node in ZeroTier Central.'));

		s = m.section(form.NamedSection, 'global', 'zerotier', _('Service'));
		s.anonymous = true;

		o = s.option(form.Flag, 'enabled', _('Enable ZeroTier'));
		o.rmempty = false;
		o.default = '0';

		o = s.option(form.Value, 'port', _('Listening port'));
		o.datatype = 'range(0,65535)';
		o.placeholder = '9993';
		o.rmempty = true;
		o.description = _('Leave empty for 9993, or set 0 to let the daemon pick a random port.');

		s = m.section(form.TypedSection, 'network', _('Networks'));
		s.anonymous = false;
		s.addremove = true;
		// A named typed section is headed with its UCI section name (LuCI
		// hardcodes that in form.TypedSection); the network ID is the first
		// field inside, so no separate title hook exists here.

		o = s.option(form.Value, 'id', _('Network ID'));
		o.rmempty = false;
		o.datatype = 'hexstring';
		o.placeholder = '0123456789abcdef';
		o.description = _('The 16-character hexadecimal network ID shown in ZeroTier Central.');
		o.validate = function(section_id, value) {
			if (!/^[0-9a-f]{16}$/i.test(value || ''))
				return _('Network ID must be 16 hexadecimal characters.');
			return true;
		};

		o = s.option(form.Flag, 'allow_managed', _('Allow managed addresses and routes'));
		o.default = '1';

		o = s.option(form.Flag, 'allow_global', _('Allow global (public) addresses'));
		o.default = '0';

		o = s.option(form.Flag, 'allow_default', _('Allow default route'));
		o.default = '0';

		o = s.option(form.Flag, 'allow_dns', _('Allow DNS settings'));
		o.default = '0';
		o.description = _('Accepting DNS or the default route from a network can override how this ' +
			'router resolves names and routes traffic; leave both off unless the network is trusted.');

		s = m.section(form.NamedSection, 'global', 'zerotier', _('Status'));
		s.anonymous = true;

		o = s.option(form.DummyValue, '_status', _('Runtime status'));
		o.rawhtml = true;
		o.cfgvalue = function() {
			if (!info)
				return '<em>' + escapeHTML(_('The service is not running. Enable it above and click Save & Apply.')) + '</em>';

			var rows = [
				'<div><strong>' + escapeHTML(_('Node ID')) + ':</strong> <code>' +
					escapeHTML(info.address) + '</code></div>',
				'<div><strong>' + escapeHTML(_('Version')) + ':</strong> ' +
					escapeHTML(info.version) + '</div>',
				'<div><strong>' + escapeHTML(_('Online')) + ':</strong> ' +
					(info.online ? escapeHTML(_('Yes')) : escapeHTML(_('No'))) + '</div>'
			];

			if (Array.isArray(nets) && nets.length > 0) {
				var items = nets.map(function(n) {
					var addrs = (n.assignedAddresses || []).join(', ');
					return '<li><code>' + escapeHTML(n.id) + '</code> — ' +
						escapeHTML(statusLabel(n.status)) +
						(addrs ? ' — ' + escapeHTML(addrs) : '') + '</li>';
				}).join('');
				rows.push('<div><strong>' + escapeHTML(_('Joined networks')) + ':</strong>' +
					'<ul style="margin:0.2em 0 0 1.2em">' + items + '</ul></div>');
			} else {
				rows.push('<div>' + escapeHTML(_('No network is configured yet.')) + '</div>');
			}

			rows.push('<div style="margin-top:0.4em"><em>' +
				escapeHTML(_('A new node stays unauthorised until it is ticked in ZeroTier Central; ' +
					'until then the network status reads ACCESS_DENIED.')) + '</em></div>');

			return rows.join('');
		};

		m.handleSaveApply = function(ev) {
			return form.Map.prototype.handleSaveApply.call(this, ev).then(function() {
				return fs.exec('/etc/init.d/zerotier', [ 'restart' ]).catch(function() {});
			});
		};

		return m.render();
	}
});
