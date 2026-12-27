# CorneliaWS — Linux and Windows

A lightweight native C99 web server with a shared HTTP and authentication core.

**Unified integration branch:** see [UNIFIED.md](UNIFIED.md) for the current
build commands, password migration, feature differences and regression tests.
The Windows implementation is documented in [WINDOWS.md](WINDOWS.md).
The original Linux documentation follows. Historical preview installation
directions in other documents are superseded by UNIFIED.md.

The shared password format is now PBKDF2-HMAC-SHA256. Existing DES records
must be regenerated, and local password files and private keys must not be
committed. See [AUTH.md](AUTH.md).


<div >
<a href="http://194.104.94.83/">
    <img src="http://194.104.94.83/images/banner.jpg" alt="Logo" width="600" >
  </a>
 
</div>

******************************************************
*  Welcome to Cornelia Web Server                    
*  CrazedoutSoft 2022 by Fredrik Roos.
*  https://194.104.94.83/ (Official page)       
*  http://crazedout.com info@crazedout.com   
*  https://github.com/openssl                      
******************************************************

<b>Quick start:</b><br>
Ubuntu:<br><i>sudo apt update<br>
sudo apt install zlib1g-dev</i>
><b>Install gcc and make</b><br>
><b>git clone https://github.com/Xtracter/corneliaws</b><br>
><b>cd cornelia</b><br>
><b>./build_all no-ssl-no-warn</b>  [<i>no_ssl-no-warn</i> excludes problems with ssl/tls and compiler warnings]<br>
><b>export CORNELIA_HOME=[current_dir]</b><br>
><b>bin/cornelia.sh start http</b><br>
><b>Result in prompt:</b><br>
><b>Cornelia listening on 8080 [HTTP]</b><br>
><a href="http://localhost:8080">http://localhost:8080</a>
<br/>
><a href="https://crazedout.com/corny.mp4">Installation video</a>
<hr>
<b>RECOMMENDED: FULL INSTRUCTIONS:</b>
<p>

goto cornelia install directory.<br/>

set env CORNELIA_HOME to cornelia install dir.
(export CORNELIA_HOME=<path to cornelia>)

If you start bin/startup.sh from cornelia directory CORNELIA_HOME is set to pwd.

Default HTTP port is 8080, SSL/TLS 8443 and SSL/SSL 8444. Edit this in conf/corny.conf

>make (or 'make no_ssl' for http only)<br/>
>bin/cornalia.sh start/stop/status script.(may have to chmod 755 on *.sh files in /bin)<br/>
>bin/cornelia.sh start http starts - http server only.<br/>
>bin/cornelia.sh start tls starts - tls server only.<br/>
>bin/cornelia.sh start ssl (Deprecated)<br/>

The same applies to bin/cornelia.sh stop<p/>

If you want to be able to start Cornelia without the <i>bin/startup.sh</i> script<br/>
and the openssl libs are not in /usr/lib, then LD_LIBRARY_PATH need to be set.<p/>

>export LD_LIBRARY_PATH=$CORNELIA_HOME/openssl<p/>

If lib errors appears in make process or runtime you may have to copy: <br/>
 openssl/libcrypto.so, openssl/libcrypto.so.3, openssl/libssl.so and openssl/libssl.so.3 <br/>
to /usr/lib<p/>

<p>
test if you have php-cgi installed<br/>
>which php-cgi
<p/>
otherwise download and install php-cgi like so (Ubuntu):<br/>

>sudo apt install php<br/>
>sudo apt install php-cgi<p/>

Root directory by default is set to $CORNELIA_HOME/www. In "www" there are a numbers of test files for various stuff.</br>
Delete these files at your own discretion. Please leave "www/res" as the icons for dir listing resides there - by default.<br/> 
If you change the root directory, Cornelia will still look for these icons in /res so a sym link or actual move is recommended.<p/>
<p/>

<b>HTTP request methods</b><br>
Cornelia allows GET,POST,HEAD and OPTIONS default.<br>
>Set config server.allow.http.put=yes if yu want to allow PUT.
>Set config server.allow.http.delete=yes if yu want to allow DELETE.
>Set confif server.rest.path=<allowed path> to restrict PUT and DELETE requests.
Warning: Since PUT and DELETE writes to disk a PUT/DELETE path should be behind Basic-Authentication.
<p>

<b>PUT example</b><br>
>curl -X PUT -H 'Content-Type: application/json' -d '{"name":"James", ...}' localhost:8080/rest/file.json<br>

<b>DELETE example</b><br>
>curl -X DELETE -H localhost:8080/rest/file.json<br>

<p/>


<b>Warning: Since Cornelias primary purpose is for development the header 'Access-Control-Allow-Origin' is set to '*' by default.<br>
This is dangerous in a open context. Change this in conf/Access-Control-Allow.txt<p/>
</b>
<p />

<b>User enpoints</b><br>
Set up virtual endpoints:<br>
In conf/corny:<br>
[virtual_files]<br>
#endpoint path file<br>
/myendpoint / my_repsponse_file.pl<br>
[virtual_files]<p>

><b>Set up custum endpoints on cmd line:</b><br>
>bin/cornelia_d -uep:/myendpoint%file:myjson.js%application/json<br>
>bin/cornelia_d -uep:/myendpoint%{\\\"my\\\":\\\"json\\\"}%application/json<br>
>If <i>Content-Type</i> is omitted - application/json is default.<br>
><b>http://localhost:8080/myendpoint</b> will respond with supplied response (or from file) with <i>Content-Type</i> or application/json if omitted.
<p>

<b>Proxy relaying:</b></br>
By setting cmd line -proxy Cornelia acts as a proxy relaying all trafic to a different target.</br>
>localhost=remote_host:port:type (http or ssl) (host=host in browser address)</br>
Example: -proxy:local_nickname=google.com:443:ssl<br>
>By setting host to 'all'. All requests will be forwarded to new_host:port.<br>
The local host must be HTTP at this time. Remote host can be HTTP or HTTPS.
</p>

<b>OpenSSL:</b><br/>
If you can't build Cornelia with the OpenSSL headers and libs provided you <br/>
must compile your own OpenSLL libs and replace them in dir openssl<br/>
https://github.com/openssl
<p>
<b> ! You should of course replace the default cert/keys with your own using cert/make_ssl_cert and/or cert/make_tls_cert !</b>
<p>
Cornelia handles all default CGI such as plain c binaries, shell script, perl and so on.<br/>
PHP is handled by php-cgi.
Cornelia also includes a home brewed simple version of JSP <a href="JSPZ.md">JSPZ.md</a>.
<p/>

Good Luck / Fredrik. 



## Ubuntu build dependencies

Install the required packages before building:

    sudo apt update
    sudo apt install build-essential libssl-dev zlib1g-dev python3 openssl

Build:

    ./build_all

Run HTTP and HTTPS smoke tests:

    python3 tests/linux-smoke.py
    python3 tests/linux-smoke.py --tls
