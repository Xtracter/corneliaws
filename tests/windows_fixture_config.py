"""Portable configuration for the static and CGI Windows smoke fixtures."""


def windows_fixture_config(*mappings):
    # Tests must never load a developer's absolute PHP/Python interpreter
    # paths, document root, bind address or optional feature settings.
    config = (
        "[server_conf]\n"
        "server.name=CorneliaWindowsSmoke\n"
        "server.bind.address=127.0.0.1\n"
        "server.port=8080\nserver.tls.port=8443\n"
        "server.tls.certcrt=cert/windows-cert.pem\n"
        "server.tls.keycrt=cert/windows-key.pem\n"
        "server.www_root=www\nserver.default_page=index.html\n"
        "server.allow_dir_listning=no\n"
        "server.max.keep_alive.requests=100\n"
        "server.keep_alive.timeout=2000000\n"
        "server.max_post_data=2097152\n"
        "server.cgi-bin=cgi-bin\n"
        "server.allow.http.put=no\nserver.allow.http.delete=no\n"
        "[server_conf]\n"
        "[auth_conf]\n"
        "auth.realms=admin,rest,uploads\n"
        "auth.admin.path=/admin\nauth.admin.users=admin.passwd\n"
        "auth.rest.path=/rest\nauth.rest.users=admin.passwd\n"
        "auth.uploads.path=/uploads\nauth.uploads.users=uploads.passwd\n"
        "[auth_conf]\n"
    )
    if mappings:
        config += "[cgi_exec_conf]\n" + "\n".join(mappings) + "\n[cgi_exec_conf]\n"
    return config
