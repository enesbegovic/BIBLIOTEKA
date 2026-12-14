#include <mutex>
#include <map>
#include <chrono>
#include <sodium.h>
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <iostream>
#include "Baza.h"
using json = nlohmann::json;
struct Sesija {
	string username;
	string uloga;
	std::chrono::steady_clock::time_point istice;
};
struct Pokusaji {
	int brojPokusaja = 0;
	std::chrono::steady_clock::time_point BlokadaDo{};
};
string PozivalacIzTokena(const httplib::Request& req, std::map<string, Sesija>& sesije, std::mutex& sesijeMutex) {
	string auth = req.get_header_value("Authorization");
	string Prefiks = "Bearer ";
	if (auth.rfind(Prefiks, 0) != 0) {
		return "";
	}
	string token = auth.substr(Prefiks.size());
	auto it = sesije.find(token);
	if (it == sesije.end()) {
		return "";
	}
	return it->second.username;
}
int main() {
	if (sodium_init() < 0) {
		std::cout << "libsodium nije inicijalizovan" << std::endl;
		return 1;
	}
	Baza baza("BIBLIOTEKA.db");
	std::map<string, Sesija>sesije;
	std::map<string, Pokusaji>pokusaji;
	std::mutex sesijeMutex;
	std::mutex ulogeMutex;
	baza.KreirajTabele();
	httplib::SSLServer server("cert.pem","key.pem");
	if (!server.is_valid()) {
		std::cout << "Greska:certifikat ili kljuc nije ucitan" << std::endl;
		return 1;
	}
	server.set_pre_routing_handler(
		[&sesije,&sesijeMutex](const httplib::Request& req, httplib::Response& res) {
			if (req.path == "/"||req.path=="/register"||req.path=="/login")
				return httplib::Server::HandlerResponse::Unhandled;
            
			string auth = req.get_header_value("Authorization");
			string Prefiks = "Bearer ";
			if (auth.rfind(Prefiks, 0) == 0) {
				string token = auth.substr(Prefiks.size());
				std::lock_guard<std::mutex>lock(sesijeMutex);
				auto it = sesije.find(token);
				if (it != sesije.end() && it->second.istice > std::chrono::steady_clock::now()) {
					bool DozvoljenoPrijavljenima = (req.method == "GET" && (req.path.rfind("/knjige", 0) == 0 || req.path == "/moje-posudbe"))
						|| req.path == "/logout";
					if (DozvoljenoPrijavljenima) {
						return httplib::Server::HandlerResponse::Unhandled;
					}
					if (it->second.uloga == "admin") {
						return httplib::Server::HandlerResponse::Unhandled;
					}
					res.status = 403;
					res.set_content("{\"Greska\":\"Nemate dozvolu za ovu akciju\"}", "application/json");
					return httplib::Server::HandlerResponse::Handled;
					
				}
			}
			res.status = 401;
			res.set_content("{\"Greska\":\"Nevazeci ili istekao token\"}", "application/json");
			return httplib::Server::HandlerResponse::Handled;
		});
	server.Put("/korisnici/:username/uloga", [&baza, &sesije, &sesijeMutex, &ulogeMutex](const httplib::Request& req, httplib::Response& res) {
		json tijelo = json::parse(req.body, nullptr, false);
		if (tijelo.is_discarded() || !tijelo.is_object() || !tijelo.contains("uloga") || !tijelo["uloga"].is_string()) {
			res.status = 400;
			res.set_content("{\"Greska\":\"Neispravno tijelo zahtjeva\"}", "application/json");
			return;
		}
		string NovaUloga = tijelo["uloga"];
		if (NovaUloga != "admin" && NovaUloga != "korisnik") {
			res.status = 400;
			res.set_content("{\"Greska\":\"Nedozvoljena uloga\"}", "application/json");
			return;
		}
		string auth = req.get_header_value("Authorization");
		string Prefiks = "Bearer ";
		string token = auth.substr(Prefiks.size());
		string pozivalac;
		{
			std::lock_guard<mutex>lockSesije(sesijeMutex);
			auto it = sesije.find(token);
			if (it == sesije.end()) {
				res.status = 401;
				res.set_content("{\"Greska\":\"Neispravan token\"}", "application/json");
				return;
			}
			pozivalac = it->second.username;
		}
		string meta = req.path_params.at("username");
		std::lock_guard<mutex>lockMutex(ulogeMutex);
		string StaraUloga = baza.UzmiUlogu(meta);
		if (StaraUloga.empty()) {
			res.status = 404;
			res.set_content("{\"Greska\":\"Korisnik ne postoji\"}", "application/json");
			return;
		}
		if (StaraUloga == NovaUloga) {
			res.status = 200;
			res.set_content("{\"Poruka\":\"Uloga je vec postavljena\"}", "application/json");
			return;
		}
		if (StaraUloga == "admin") {
			int BrojAdmina = baza.BrojAdmina("admin");
			if (BrojAdmina < 0) {
				res.status = 500;
				res.set_content("{\"Greska\":\Greska baze\"}", "application/json");
				return;
			}
			if (BrojAdmina <= 1 || meta == pozivalac) {
				res.status = 409;
				res.set_content("{\"Greska\":\"Ne mozete ukloniti zadnjeg admina ili sebe\"}", "application/json");
				return;
			}
		}
		if (!baza.PostaviUlogu(meta, NovaUloga)) {
			res.status = 500;
			res.set_content("{\"Greska\":\"Neuspjelo azuriranje uloge\"}", "application/json");
			return;
		}
		{
			std::lock_guard<mutex>lockSesije(sesijeMutex);
			for (auto it = sesije.begin(); it != sesije.end();) {
				if (it->second.username == meta) {
					it = sesije.erase(it);
				}
				else {
					++it;
				}
			}
			res.status = 200;
			res.set_content("{\"Poruka\":\"Uloga uspijesno azurirana\"}", "application/json");
		}
		});
	server.Put("/korisnici/:username/clan", [&baza, &ulogeMutex](const httplib::Request& req, httplib::Response& res) {
		json tijelo = json::parse(req.body, nullptr, false);
		if (tijelo.is_discarded() || !tijelo.is_object() || !tijelo.contains("brojclanskekartice") || !tijelo["brojclanskekartice"].is_string()) {
			res.status = 400;
			res.set_content("{\"Greska\":\"Nevalidno tijelo\"}", "application/json");
			return;
		}
		string ClanskaKartica = tijelo["brojclanskekartice"];
		string Meta = req.path_params.at("username");
		std::lock_guard<mutex>lockuloge(ulogeMutex);
		if (baza.UzmiUlogu(Meta).empty()) {
			res.status = 404;
			res.set_content("{\"Greska\":\"Korsinik ne postoji\"}", "application/json");
			return;
		}
		int ClanID = baza.ClanPostoji(ClanskaKartica);
		if (ClanID == -1) {
			res.status = 404;
			res.set_content("{\"Greska\":\"Clan ne postoji\"}", "application/json");
			return;
		}
		if (baza.ClanImaRacun(ClanID)) {
			res.status = 409;
			res.set_content("{\"Greska\":\"Clan vec ima racun\"}", "application/json");
			return;
		}
		if (!baza.PoveziClanaSaRacunom(Meta, ClanskaKartica)) {
			res.status = 500;
			res.set_content("{\"Greska\":\"Neuspijesno povezivanje clana i racuna\"}", "application/json");
			return;
		}
		res.status = 200;
		res.set_content("{\"Poruka\":\"Uspijesno povezani clan i racun\"}", "application/json");
		});
	server.Get("/", [](const httplib::Request& req, httplib::Response& res) {
		res.set_content("Server Radi!", "text/plain");
		});
	server.Post("/register", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string Username = tijelo.at("username");
			string password = tijelo.at("password");
			char hash[crypto_pwhash_STRBYTES];
			if (crypto_pwhash_str(hash, password.c_str(), password.size(), crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0) {
				res.status = 500;
				res.set_content("{\"Greska\":\"Hashiranje nije uspijelo\"}", "application/json");
				return;
			}
			baza.DodajKorisnika(Username, hash);
			json Poruka;
			Poruka["Poruka"] = "Korisnik Uspijesno Dodan";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/login", [&baza,&sesije,&sesijeMutex,&pokusaji](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string username = tijelo.at("username");
			string password = tijelo.at("password");
			auto sada = std::chrono::steady_clock::now();
			{
				std::lock_guard<mutex>lock(sesijeMutex);
				auto it = pokusaji.find(username);
				if (it != pokusaji.end() && it->second.brojPokusaja>=5) {
					if (it->second.BlokadaDo > sada) {
						auto preostalo = std::chrono::duration_cast<std::chrono::seconds>(it->second.BlokadaDo - sada).count();
						res.status = 429;
						res.set_header("Retry-After", std::to_string(preostalo));
						res.set_content("{\"Greska\":\"Previse pogresnih pokusaja, pokusajte kasnije\"}", "application/json");
						return;
					}
					pokusaji.erase(it);
				}
			}
			string hash = baza.UzmiHash(username);
			if (hash.empty() || crypto_pwhash_str_verify(hash.c_str(), password.c_str(), password.size()) != 0) {
				{
					std::lock_guard<mutex>lock(sesijeMutex);
					auto& p = pokusaji[username];
					p.brojPokusaja++;
					if (p.brojPokusaja >= 5) {
						p.BlokadaDo = sada + std::chrono::minutes(10);
					}
				}
				res.status = 401;
				res.set_content("{\"Greska\":\"Pogresno Korisnicko Ime ili Pogresna Lozinka\"}", "application/json");
				return;
			}
			unsigned char bajtovi[32];
			randombytes_buf(bajtovi, sizeof bajtovi);
			char token[sodium_base64_ENCODED_LEN(sizeof bajtovi, sodium_base64_VARIANT_URLSAFE_NO_PADDING)];
			sodium_bin2base64(token, sizeof token, bajtovi, sizeof bajtovi, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
			string uloga = baza.UzmiUlogu(username);
			{
				std::lock_guard<mutex>lock(sesijeMutex);
				pokusaji.erase(username);
				for (auto it = sesije.begin(); it != sesije.end();) {
					if (it->second.istice < std::chrono::steady_clock::now()) {
						it = sesije.erase(it);
					}
					else {
						++it;
					}
				}
				sesije[token] = { username, uloga, std::chrono::steady_clock::now() + std::chrono::hours(1)};
		
			}
			json Poruka;
			Poruka["Token"] = token;
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/logout", [&sesije, &sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		string auth = req.get_header_value("Authorization");
		string Prefiks = "Bearer ";
		string token = auth.substr(Prefiks.size());
		{
			std::lock_guard<mutex>lock(sesijeMutex);
			sesije.erase(token);
		}
		res.status = 200;
		res.set_content("{\"Poruka\":\"Odjava uspijesna\"}", "application/json");
		});
	server.Get("/knjige", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Knjiga>knjige = baza.UzmiSveKnjige();
		std::cout << "Broj Knjiga Vracen Iz Baze:" << knjige.size() << std::endl;
		json rezultat = json::array();
		for (const auto& k : knjige) {
			json jk;
			jk["ID"] = k.ID;
			jk["Naslov"] = k.Naslov;
			jk["Autor"] = k.Autor;
			jk["ISBN"] = k.ISBN;
			rezultat.push_back(jk);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/knjige", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);

			string naslov = tijelo.at("naslov");
			string autor = tijelo.at("autor");
			string isbn = tijelo.at("isbn");

			baza.DodajKnjigu(naslov, autor, isbn);

			json odgovor;
			odgovor["Poruka:"] = "Knjiga uspijesno dodana";
			res.status = 201;
			res.set_content(odgovor.dump(4), "application/json");
		}
		catch(const std::exception&e){
			json greska;
			greska["Greska:"] = e.what();
			res.status = 400;
			res.set_content(greska.dump(4), "application/json");
		}
		});
	server.Delete("/knjige/:isbn", [&baza](const httplib::Request& req, httplib::Response& res) {
		string isbn = req.path_params.at("isbn");

		baza.ObrisiKnjigu(isbn);

		json odgovor;
		odgovor["Poruka"] = "Knjiga Uspijesno obrisana";
		res.set_content(odgovor.dump(4), "application/json");
		});
	server.Get("/knjige/:isbn", [&baza](const httplib::Request& req, httplib::Response& res) {
		string isbn = req.path_params.at("isbn");
		std::vector<Knjiga>knjige = baza.UzmiSveKnjige();
		for (const auto& k : knjige) {
			if (k.ISBN == isbn) {
				json jk;
				jk["ID"] = k.ID;
				jk["Naslov"] = k.Naslov;
				jk["Autor"] = k.Autor;
				jk["ISBN"] = k.ISBN;
				res.set_content(jk.dump(4), "application/json");
				return;
			}
		}
		json Greska;
		Greska["greska"] = "Nepostoji knjiga sa trazenim ISBN-om";
		res.status = 404;
		res.set_content(Greska.dump(4), "application/json");
		});
	server.Get("/clanovi", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Clanovi>clanovi = baza.UzmiSveClanove();
		std::cout << "Broj Clanova Vracen Iz Baze:" << clanovi.size() << endl;
		json rezultat = json::array();
		for (const auto& c : clanovi) {
			json jc;
			jc["ID"] = c.ID;
			jc["Ime i Prezime"] = c.ImePrezime;
			jc["Broj Clanske Kartice"] = c.BrojClanskeKartice;
			rezultat.push_back(jc);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/clanovi", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);

			string ImePrezime = tijelo.at("Ime i Prezime");
			string BrojClanskeKartice = tijelo.at("Broj Clanske Kartice");

			baza.DodajClana(ImePrezime, BrojClanskeKartice);

			json Odgovor;
			Odgovor["Poruka:"] = "Clan uspijesno registrovan";
			res.status = 201;
			res.set_content(Odgovor.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska:"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Delete("/clanovi/:BrojClanskeKartice", [&baza](const httplib::Request& req, httplib::Response& res) {
		string BrojClanskeKartice = req.path_params.at("BrojClanskeKartice");
		baza.ObrisiClana(BrojClanskeKartice);
		json Odgovor;
		Odgovor["Poruka:"] = "Clan uspijesno uklonjen";
		res.set_content(Odgovor.dump(4), "application/json");
		});
	server.Get("/Clanovi/:BrojClanskeKartice", [&baza](const httplib::Request& req, httplib::Response& res) {
		string brojclanskekartice = req.path_params.at("BrojClanskeKartice");
		std::vector<Clanovi>clanovi = baza.UzmiSveClanove();
		for (const auto& c : clanovi) {
			if (c.BrojClanskeKartice == brojclanskekartice) {
				json jc;
				jc["ID"] = c.ID;
				jc["Ime i Prezime"] = c.ImePrezime;
				jc["Broj Clanske Kartice"] = c.BrojClanskeKartice;
				res.set_content(jc.dump(4), "application/json");
				return;
			}
		}
		json Greska;
		Greska["Greska:"] = "Ne postoji clan sa trazenom clanskom karticom";
		res.status = 404;
		res.set_content(Greska.dump(4), "application/json");
		});
	server.Get("/posudbe", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Posudbe>posudbe = baza.UzmiSvePosudbe();
		std::cout << "Broj posudbi vracen iz baze:" << posudbe.size() << endl;
		json rezultat = json::array();
		for (const auto& p : posudbe) {
			json jp;
			jp["Ime i Prezime Clana"] = p.ImeClana;
			jp["Broj Clanske Kartice"] = p.BrojClanske;
			jp["Naslov Knjige"] = p.NaslovKnjige;
			jp["Datum Posudbe"] = p.DatumPosudbe;
			jp["Vracena"] = p.Vracena;
			jp["Datum Vracanja"] = p.DatumVracanja;
			rezultat.push_back(jp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Get("/moje-posudbe", [&baza,&sesije,&sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		auto UserName = PozivalacIzTokena(req, sesije, sesijeMutex);
		int ClanID = baza.UzmiClanID(UserName);
		if (ClanID == -1) {
			res.status = 403;
			res.set_content("{\"Greska\":\"Racun nije povezan sa clanom\"}", "application/json");
			return;
		}
		std::vector<Posudbe>posudbe = baza.UzmiMojePosudbe(ClanID);
		std::cout << "Broj posudbi vracenih iz baze:" << posudbe.size() << std::endl;
		json rezultat = json::array();
		for (const auto& p : posudbe) {
			json jp;
			jp["Ime i Prezime Clana"] = p.ImeClana;
			jp["Broj Clanske Kartice"] = p.BrojClanske;
			jp["Naslov Knjige"] = p.NaslovKnjige;
			jp["Datum Posudbe"] = p.DatumPosudbe;
			jp["Vracena"] = p.Vracena;
			jp["Datum Vracanja"] = p.DatumVracanja;
			rezultat.push_back(jp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/posudbe", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string Clanska = tijelo.at("ClanskaKartica");
			string Isbn = tijelo.at("ISBN");
			string DatumPosudbe = tijelo.at("DatumPosudbe");
			baza.PosudiKnjigu(Clanska, Isbn, DatumPosudbe);
			json Odgovor;
			Odgovor["Poruka:"] = "Knjiga uspijesno posudjena";
			res.set_content(Odgovor.dump(4), "application/json");
		}
		catch(const std::exception&e){
			json Greska;
			Greska["Greska:"] = e.what();
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/posudbe/vrati", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string Clanska = tijelo.at("ClanskaKartica");
			string Isbn = tijelo.at("ISBN");
			string DatumVracanja = tijelo.at("DatumVracanja");
			baza.VratiKnjigu(Clanska, Isbn, DatumVracanja);
			json Odgovor;
			Odgovor["Poruka:"] = "Knjiga uspijesno vracena";
			res.set_content(Odgovor.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska:"] = e.what();
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Get("/knjige/autor/:autor", [&baza](const httplib::Request& req, httplib::Response& res) {
			string Autor = req.path_params.at("autor");
			std::vector<Knjiga>knjige = baza.UzmiSveKnjige();
			json rezultat = json::array();
			for (const auto& k : knjige) {
				if (k.Autor == Autor) {
					json jk;
					jk["ID"] = k.ID;
					jk["Naslov"] = k.Naslov;
					jk["Autor"] = k.Autor;
					jk["ISBN"] = k.ISBN;
					rezultat.push_back(jk);
				}
			}
			if (!rezultat.empty()) {
				res.set_content(rezultat.dump(4), "application/json");
				return;
			}
			json Greska;
			Greska["Greska"] = "Nepostoje Knjige Od Trazenog Autora";
			res.status = 404;
			res.set_content(Greska.dump(4), "application/json");
		
		});
	std::cout << "Server pokrenut na https://localhost:8080" << std::endl;
	server.listen("0.0.0.0", 8080);
	return 0;
}

